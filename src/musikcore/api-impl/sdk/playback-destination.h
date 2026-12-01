#pragma once

#include "playback-events.h"
#include <musikcore/audio/IPlaybackService.h>
#include <musikcore/subscriptions.hpp>
#include <musikcore/library.hpp>

namespace musik::core::net { class RemotePlayback; }
namespace musik::core::library { class RemoteLibraryService; }
namespace musik::core::audio { class LocalPlaybackService; }

namespace musik { namespace core { namespace audio {
    /* keeps existing application handles pointed at the selected player. local
    providers continue to observe their engine directly while an app controls a server. */
    class PlaybackDestination final : public std::enable_shared_from_this<PlaybackDestination> {
    public:
        PlaybackDestination(std::shared_ptr<runtime::IMessageQueue> queue, LocalPlaybackService* localEngine);
        ~PlaybackDestination();

        mc_result SelectLocal();
        mc_result SelectRemote(const std::shared_ptr<library::RemoteLibraryService>& service);
        IPlaybackService* Service() const;
        int64_t Revision() const { return this->revision; }
        std::shared_ptr<PlaybackEvents> Events() const { return this->events; }
        api::Subscriptions<>& QueueChanged() { return this->queueChanged; }

    private:
        void NotifyAll();

        const std::shared_ptr<runtime::IMessageQueue> queue;
        const std::shared_ptr<PlaybackEvents> events;
        IPlaybackService* const local;
        std::shared_ptr<net::RemotePlayback> remote;
        std::shared_ptr<library::RemoteLibraryService> server;
        int64_t revision = 0;
        api::Subscriptions<> queueChanged;
        api::Subscriptions<>::Connection localQueueChanged;
        api::Subscriptions<size_t, std::optional<api::Track>>::Connection localTrackChanged;
        std::shared_ptr<LiveObserver> localObserver;
    };
} } }
