#include <musikcore/audio/PlaybackDestination.h>
#include <musikcore/detail/state-version.hpp>
#include "playback-events.h"
#include "playback-handles.h"
#include "context-internal.h"
#include "../common/error.h"
#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/message.hpp>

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
    struct QueueObserver : std::enable_shared_from_this<QueueObserver> {
        mc_play_queue_changed_fn callback;
        void* data;
        bool pending = false;
        std::recursive_mutex mutex;

        QueueObserver(mc_play_queue_changed_fn callback, void* data) : callback(callback), data(data) {}

        void Cancel() {
            std::lock_guard lock(mutex);
            callback = nullptr;
        }

        void Notify(PlaybackEvents& events) {
            if (pending) return;
            events.Post([weak = weak_from_this()] {
                if (const auto observer = weak.lock()) {
                    std::lock_guard lock(observer->mutex);
                    observer->pending = false;
                    if (observer->callback) observer->callback(observer->data);
                }
            });
            pending = true;
        }
    };

    /* keeps one caller's event filter and pending changes. replacing the callback advances the
    version so a queued message cannot call the old user data. the callback may unsubscribe itself. */
    struct LiveObserver {
        std::recursive_mutex mutex;
        mc_playback_changed_fn callback = nullptr;
        void* data = nullptr;
        StateVersion callbackVersion = {};
        std::vector<mc_playback_event> filter;
        std::vector<mc_playback_event> pending;

        void Set(mc_playback_changed_fn next, void* userData, std::vector<mc_playback_event> events = {}) {
            std::lock_guard lock(this->mutex);
            this->callbackVersion.Advance();
            this->pending.clear();
            this->callback = next;
            this->data = userData;
            this->filter = std::move(events);
        }

        void Deliver(StateVersion postedVersion) {
            std::vector<mc_playback_event> events;
            {
                std::lock_guard lock(this->mutex);
                if (this->callbackVersion != postedVersion) {
                    return;
                }
                events.swap(this->pending);
            }

            for (const auto event : events) {
                std::lock_guard lock(this->mutex);
                /* A callback may replace or disconnect this subscription. */
                if (this->callbackVersion != postedVersion) {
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

std::shared_ptr<LiveObserver> PlaybackEvents::Subscribe(mc_playback_changed_fn callback, void* data) {
    auto observer = std::make_shared<LiveObserver>();
    observer->Set(callback, data);
    std::lock_guard lock(this->mutex);
    std::erase_if(this->observers, [](const auto& slot) {
        return slot.expired();
    });
    this->observers.push_back(observer);
    return observer;
}

void PlaybackEvents::Post(std::function<void()> deliver) {
    this->queue.Post(std::make_shared<PlaybackNotification>(this, std::move(deliver)));
}

static void notifyObserver(PlaybackEvents& events, const std::weak_ptr<LiveObserver>& weak, mc_playback_event event,
    std::vector<std::function<void()>>* ready = nullptr) {
    const auto observer = weak.lock();
    if (!observer) {
        return;
    }

    std::lock_guard lock(observer->mutex);
    if (!observer->callback ||
        (!observer->filter.empty() && std::ranges::find(observer->filter, event) == observer->filter.end()) ||
        std::ranges::find(observer->pending, event) != observer->pending.end())
    {
        return;
    }
    if (observer->pending.empty()) {
        auto deliver = [weak, callbackVersion = observer->callbackVersion] {
            if (const auto current = weak.lock()) {
                current->Deliver(callbackVersion);
            }
        };
        if (ready) {
            ready->push_back(std::move(deliver));
        }
        else {
            events.Post(std::move(deliver));
        }
    }
    observer->pending.push_back(event);
}

void PlaybackEvents::Notify(mc_playback_event event) {
    NotifyObservers(event, false);
}

void PlaybackEvents::DeliverOnOwner(mc_playback_event event) {
    NotifyObservers(event, true);
}

void PlaybackEvents::NotifyObservers(mc_playback_event event, bool dispatched) {
    if (!IsActive()) {
        return;
    }

    std::vector<std::weak_ptr<LiveObserver>> subscribers;
    {
        std::lock_guard lock(this->mutex);
        subscribers = this->observers;
    }
    std::vector<std::function<void()>> ready;
    for (const auto& weak : subscribers) {
        notifyObserver(*this, weak, event, dispatched ? &ready : nullptr);
    }
    for (const auto& deliver : ready) {
        if (!IsActive()) break;
        deliver();
    }
}

void PlaybackEvents::ProcessMessage(IMessage& message) {
    static_cast<PlaybackNotification&>(message).deliver();
}

mc_result mc_playback::Open(const mc_context& context, LocalPlaybackService& service, mc_playback** out, std::stop_token stop) {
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
        *out = new mc_playback(context, &service, events, {}, std::move(stop));
        return MC_OK;
    });
}

mc_result mc_playback::Open(const mc_context& context, const std::shared_ptr<PlaybackDestination>& destination,
    mc_playback** out)
{
    if (!destination->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    *out = new mc_playback(context, nullptr, destination->Events(), destination);
    return MC_OK;
}

mc_playback::mc_playback(const mc_context& context, LocalPlaybackService* service, std::weak_ptr<PlaybackEvents> events,
    const std::shared_ptr<PlaybackDestination>& destination, std::stop_token stop)
: localService(service)
, destination(destination)
, selectionVersion(destination ? destination->SelectionVersion() : nullptr)
, contextRef(context.WeakRef())
, stop(std::move(stop))
, owner(std::this_thread::get_id())
, events(std::move(events)) {
}

mc_playback::~mc_playback() {
    if (this->queueObserver) this->queueObserver->Cancel();
    if (this->liveObserver) {
        this->liveObserver->Set(nullptr, nullptr);
    }
}

mc_result mc_playback::SetQueueChangedCallback(mc_play_queue_changed_fn callback, void* data) {
    return RunOnDispatcherSync([&]() -> mc_result {
        const auto events = this->events.lock();
        if (!events || !events->IsActive()) return MC_ERROR_NOT_FOUND;

        if (this->queueObserver) this->queueObserver->Cancel();
        this->queueEdited.Reset();
        this->trackChanged.Reset();
        this->queueObserver.reset();
        if (callback) {
            auto observer = std::make_shared<QueueObserver>(callback, data);
            const auto notify = [weak = std::weak_ptr(observer), events = this->events](auto&&...) {
                const auto current = weak.lock();
                const auto session = events.lock();
                if (current && session && session->IsActive() && session->IsOwnerThread()) {
                    current->Notify(*session);
                }
            };
            if (const auto route = this->destination.lock()) {
                this->queueEdited = route->QueueChanged().Subscribe(notify);
            }
            else {
                this->queueEdited = this->localService->QueueEdited.Subscribe(notify);
                this->trackChanged = this->localService->TrackChanged.Subscribe(notify);
            }
            this->queueObserver = std::move(observer);
        }
        return MC_OK;
    });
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
            this->liveObserver = events->Subscribe(nullptr, nullptr);
        }
        observer = this->liveObserver;
    }
    if (observer) {
        observer->Set(callback, data, std::move(filter));
        if (callback && !this->destination.expired()) {
            notifyObserver(*events, observer, MC_PLAYBACK_CHANGED_TARGET);
        }
    }
    return MC_OK;
}

mc_result mc_playback::RunOnDispatcherSync(const std::function<mc_result()>& run) const {
    if (stop.stop_requested()) return MC_ERROR_CANCELLED;
    if (std::this_thread::get_id() == owner) return run();
    const auto session = events.lock();
    if (!session || !session->IsActive()) return MC_ERROR_NOT_FOUND;
    return ffi::dispatch::run_sync(contextRef, run, stop);
}

mc_result mc_playback::CheckSession() const {
    if (std::this_thread::get_id() != this->owner) {
        return MC_ERROR_WRONG_THREAD;
    }
    const auto events = this->events.lock();
    return events && events->IsActive() ? MC_OK : MC_ERROR_NOT_FOUND;
}
