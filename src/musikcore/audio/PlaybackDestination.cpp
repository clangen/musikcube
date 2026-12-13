#include "PlaybackDestination.h"
#include <musikcore/api-impl/sdk/playback-events.h>
#include <musikcore/net/RemotePlaybackService.h>
#include <musikcore/audio/LocalPlaybackService.h>

using namespace musik::core;
using namespace musik::core::audio;

PlaybackDestination::PlaybackDestination(std::shared_ptr<runtime::IMessageQueue> queue, LocalPlaybackService* localEngine)
: queue(std::move(queue))
, events(std::make_shared<PlaybackEvents>(*this->queue))
, local(localEngine) {
    if (localEngine) {
        this->localObserver = localEngine->Events().lock()->Subscribe([](void* data, const mc_playback_event* notification) {
            auto& selection = *static_cast<PlaybackDestination*>(data);
            if (!selection.remote) {
                const auto events = selection.events;
                events->DeliverOnOwner(notification->type);
            }
        }, this);
        /* two rows can share the same loaded track. moving between them still changes the queue highlight. */
        const auto notifyQueue = [this](auto&&...) {
            if (!this->remote) {
                this->queueChanged.Publish();
            }
        };
        this->localQueueChanged = localEngine->QueueEdited.Subscribe(notifyQueue);
        this->localTrackChanged = localEngine->TrackChanged.Subscribe(notifyQueue);
    }
}

IPlaybackService* PlaybackDestination::Service() const {
    if (this->remote) {
        return this->remote.get();
    }
    return this->local;
}

PlaybackDestination::~PlaybackDestination() {
    if (this->remote) {
        this->remote->Retire();
    }
    this->events->Close();
}

mc_result PlaybackDestination::SelectLocal() {
    if (!this->local) {
        return MC_ERROR_UNSUPPORTED;
    }
    if (this->remote) {
        auto version = this->selectionVersion->load();
        version.Advance();
        this->selectionVersion->store(version);
        this->remote->Retire();
        this->remote.reset();
        this->server.reset();
        this->NotifyAll();
    }
    return MC_OK;
}

mc_result PlaybackDestination::SelectRemote(const std::shared_ptr<library::RemoteLibraryService>& service) {
    if (service == this->server) {
        return MC_OK;
    }
    auto selectionVersion = this->selectionVersion->load();
    selectionVersion.Advance();
    /* a network callback can finish posting after the owner closes the selection.
    keep the dispatcher queue alive through the post and check the selection on delivery. */
    auto post = [queue = this->queue, events = std::weak_ptr(this->events),
        weak = weak_from_this(), selectionVersion](auto notify)
    {
        if (const auto mainDispatcher = events.lock()) {
            mainDispatcher->Post([weak, selectionVersion, notify] {
                if (const auto active = weak.lock(); active && active->selectionVersion->load() == selectionVersion) {
                    notify(*active);
                }
            });
        }
    };
    auto replacement = net::RemotePlaybackService::Open(service, [post](mc_playback_event_type event) {
        post([event](PlaybackDestination& destination) {
            if (event == MC_PLAYBACK_CHANGED_TARGET) {
                /* a connection or availability change invalidates everything the app is displaying. */
                destination.NotifyAll();
            }
            else {
                destination.events->DeliverOnOwner(event);
            }
        });
    }, [post] {
        post([](PlaybackDestination& destination) { destination.queueChanged.Publish(); });
    });
    if (auto* previous = this->Service()) {
        previous->Retire();
    }
    this->remote = std::move(replacement);
    this->server = service;
    this->selectionVersion->store(selectionVersion);
    this->NotifyAll();
    return MC_OK;
}

void PlaybackDestination::NotifyAll() {
    for (int event = MC_PLAYBACK_CHANGED_TRACK; event <= MC_PLAYBACK_CHANGED_TARGET; ++event) {
        this->events->Notify(static_cast<mc_playback_event_type>(event));
    }
    this->queueChanged.Publish();
}
