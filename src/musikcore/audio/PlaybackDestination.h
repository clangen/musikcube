#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/message.hpp>
#include <musikcore/audio/IPlaybackService.h>
#include <musikcore/subscriptions.hpp>
#include <musikcore/library.hpp>

namespace musik::core::net { class RemotePlaybackService; }
namespace musik::core::library { class RemoteLibraryService; }
namespace musik::core::audio { class LocalPlaybackService; }

namespace musik { namespace core { namespace audio {
    class PlaybackEvents;
    struct LiveObserver;

    /* keeps existing application handles pointed at the selected player. local
    providers continue to observe their engine directly while an app controls a server. */
    class PlaybackDestination final : public std::enable_shared_from_this<PlaybackDestination> {
    public:
        PlaybackDestination(std::shared_ptr<runtime::IMessageQueue> queue, LocalPlaybackService* localEngine);
        ~PlaybackDestination();

        mc_result SelectLocal();
        mc_result SelectRemote(const std::shared_ptr<library::RemoteLibraryService>& service);
        IPlaybackService* Service() const;
        StateVersion SelectionVersion() const { return this->selectionVersion; }
        std::shared_ptr<PlaybackEvents> Events() const { return this->events; }
        api::Subscriptions<>& QueueChanged() { return this->queueChanged; }

    private:
        void NotifyAll();

        const std::shared_ptr<runtime::IMessageQueue> queue;
        const std::shared_ptr<PlaybackEvents> events;
        IPlaybackService* const local;
        std::shared_ptr<net::RemotePlaybackService> remote;
        std::shared_ptr<library::RemoteLibraryService> server;
        /* switching destinations invalidates work captured for the previous selection. */
        StateVersion selectionVersion = {};
        api::Subscriptions<> queueChanged;
        api::Subscriptions<>::Connection localQueueChanged;
        api::Subscriptions<size_t, std::optional<api::Track>>::Connection localTrackChanged;
        std::shared_ptr<LiveObserver> localObserver;
    };
} } }
