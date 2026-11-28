#include "playback-events.h"
#include "playback-handles.h"
#include "../common/error.h"
#include <musikcore/audio/PlaybackService.h>
#include <musikcore/common/runtime/Message.h>

#include <atomic>
#include <algorithm>
#include <mutex>
#include <utility>

using namespace musik::core;
using namespace musik::core::audio;
using namespace musik::core::library;
using namespace musik::core::runtime;

namespace musik::core::audio {
    /* remembers a caller's queue-change callback. several edits before dispatch only need
    one callback because the caller reads the latest queue snapshot. */
    struct QueueObserver {
        mc_play_queue_changed_fn callback;
        void* data;
        bool pending = false;
    };

    /* keeps one caller's event filter and pending changes. replacing the callback advances the
    generation so a queued message cannot call the old user data. the callback may unsubscribe itself. */
    struct LiveObserver {
        std::recursive_mutex mutex;
        mc_playback_changed_fn callback = nullptr;
        void* data = nullptr;
        uint64_t generation = 0;
        std::vector<mc_playback_event> filter;
        std::vector<mc_playback_event> pending;

        void Set(mc_playback_changed_fn next, void* userData, std::vector<mc_playback_event> events = {}) {
            std::lock_guard lock(this->mutex);
            ++this->generation;
            this->pending.clear();
            this->callback = next;
            this->data = userData;
            this->filter = std::move(events);
        }

        void Deliver(uint64_t postedGeneration) {
            std::vector<mc_playback_event> events;
            {
                std::lock_guard lock(this->mutex);
                if (this->generation != postedGeneration) {
                    return;
                }
                events.swap(this->pending);
            }

            for (const auto event : events) {
                std::lock_guard lock(this->mutex);
                /* A callback may replace or disconnect this subscription. */
                if (this->generation != postedGeneration) {
                    return;
                }
                this->callback(this->data, event);
            }
        }
    };

    /* carries a callback to the owner thread; its target lets shutdown discard it before delivery. */
    class PlaybackNotification final : public Message {
    public:
        PlaybackNotification(IMessageTarget* target, std::function<void()> deliver)
        : Message(target, 0, 0, 0)
        , deliver(std::move(deliver)) {}

        std::function<void()> deliver;
    };
}

PlaybackEvents::PlaybackEvents(IMessageQueue& queue)
: queue(queue) {
    queue.Register(this);
}

PlaybackEvents::~PlaybackEvents() {
    Close();
}

void PlaybackEvents::Close() {
    if (this->active.exchange(false)) {
        this->queue.Unregister(this);
    }
}

void PlaybackEvents::Add(const std::shared_ptr<LiveObserver>& observer) {
    std::lock_guard lock(this->mutex);
    std::erase_if(this->observers, [](const auto& slot) {
        return slot.expired();
    });
    this->observers.push_back(observer);
}

void PlaybackEvents::Post(std::function<void()> deliver) {
    this->queue.Post(std::make_shared<PlaybackNotification>(this, std::move(deliver)));
}

void PlaybackEvents::Notify(mc_playback_event event) {
    if (!IsActive()) {
        return;
    }

    std::vector<std::weak_ptr<LiveObserver>> subscribers;
    {
        std::lock_guard lock(this->mutex);
        subscribers = this->observers;
    }
    for (const auto& weak : subscribers) {
        const auto observer = weak.lock();
        if (!observer) {
            continue;
        }

        std::lock_guard lock(observer->mutex);
        if (!observer->callback ||
            (!observer->filter.empty() && std::ranges::find(observer->filter, event) == observer->filter.end()) ||
            std::ranges::find(observer->pending, event) != observer->pending.end())
        {
            continue;
        }
        if (observer->pending.empty()) {
            Post([weak, generation = observer->generation] {
                if (const auto current = weak.lock()) {
                    current->Deliver(generation);
                }
            });
        }
        observer->pending.push_back(event);
    }
}

void PlaybackEvents::ProcessMessage(IMessage& message) {
    static_cast<PlaybackNotification&>(message).deliver();
}

mc_result mc_playback::Open(PlaybackService& service, mc_playback** out) {
    if (!out || *out) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    const auto events = service.Events().lock();
    if (!events || !events->IsActive()) {
        return MC_ERROR_NOT_FOUND;
    }
    if (!events->IsOwnerThread()) {
        return MC_ERROR_WRONG_THREAD;
    }
    return ffi::exception_barrier(nullptr, [&] {
        *out = new mc_playback(service, events);
        return MC_OK;
    });
}

mc_playback::mc_playback(PlaybackService& service, std::weak_ptr<PlaybackEvents> events)
: service(service)
, owner(std::this_thread::get_id())
, events(std::move(events)) {
}

mc_playback::~mc_playback() {
    if (this->liveObserver) {
        this->liveObserver->Set(nullptr, nullptr);
    }
}

mc_result mc_playback::SetQueueChangedCallback(mc_play_queue_changed_fn callback, void* data) {
    const auto status = this->CheckSession();
    if (status != MC_OK) {
        return status;
    }

    if (callback && !this->queueObserver) {
        this->queueEdited = this->service.QueueEdited.Subscribe([this] {
            this->OnQueueChanged();
        });
        this->trackChanged = this->service.TrackChanged.Subscribe([this](size_t, std::optional<api::TrackView>) {
            this->OnQueueChanged();
        });
    }
    else if (!callback) {
        this->queueEdited.Reset();
        this->trackChanged.Reset();
    }
    /* Replacing a subscription invalidates any delivery posted for its user data. */
    this->queueObserver = callback ? std::make_shared<QueueObserver>(QueueObserver { callback, data }) : nullptr;
    return MC_OK;
}

mc_result mc_playback::SetChangedCallback(
    mc_playback_changed_fn callback, void* data, std::vector<mc_playback_event> filter) {
    const auto events = this->events.lock();
    if (!events || !events->IsActive()) {
        return MC_ERROR_NOT_FOUND;
    }

    std::shared_ptr<LiveObserver> observer;
    {
        std::lock_guard lock(this->liveRegistrationMutex);
        if (callback && !this->liveObserver) {
            auto slot = std::make_shared<LiveObserver>();
            events->Add(slot);
            this->liveObserver = std::move(slot);
        }
        observer = this->liveObserver;
    }
    if (observer) {
        observer->Set(callback, data, std::move(filter));
    }
    return MC_OK;
}

void mc_playback::OnQueueChanged() {
    if (this->CheckSession() != MC_OK || !this->queueObserver || this->queueObserver->pending) {
        return;
    }

    /* Coalesce notifications and invalidate queued delivery on replacement. */
    const auto session = this->events.lock();
    if (!session) {
        return;
    }
    session->Post([weak = std::weak_ptr(this->queueObserver)] {
        if (const auto observer = weak.lock()) {
            observer->pending = false;
            observer->callback(observer->data);
        }
    });
    this->queueObserver->pending = true;
}

mc_result mc_playback::CheckSession() const {
    if (std::this_thread::get_id() != this->owner) {
        return MC_ERROR_WRONG_THREAD;
    }
    const auto events = this->events.lock();
    return events && events->IsActive() ? MC_OK : MC_ERROR_NOT_FOUND;
}
