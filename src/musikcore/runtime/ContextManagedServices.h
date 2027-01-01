#pragma once

#include <musikcore/context.h>
#include <musikcore/library/Library.h>
#include <musikcore/media.h>
#include <musikcore/message.hpp>
#include <musikcore/player.h>
#include <memory>
#include <vector>

namespace musik { namespace core {
    namespace audio {
        class LocalPlaybackService;
        class PlaybackDestination;
    }
    namespace plugin { class PluginPlaybackRemotes; }
} }

namespace musik { namespace core { namespace ffi {
    class CoreNotifications;
    class MediaSession;
    class UriPlayer;

    /* the context owns these services and stops them on its dispatcher. */
    class ContextManagedServices final : private runtime::IMessageTarget {
    public:
        explicit ContextManagedServices(mc_context& context);
        ContextManagedServices(const ContextManagedServices&) = delete;
        ~ContextManagedServices() override;

        ContextManagedServices& operator=(const ContextManagedServices&) = delete;

        void Start(uint32_t flags, mc_log_fn log, void* logData);
        void Stop();
        mc_result CreatePlayer(mc_player** out);
        mc_result CreateMediaStream(
            const char* uri, mc_media_open_flags flags, mc_media_stream** output, mc_error** error);
        mc_result OpenPlayback(mc_playback** out);
        void RestorePlaybackSource(const library::Library::Shared& source);
        mc_result ConfigurePlaybackDestination(
            mc_playback_destination destination, const library::Library::Shared& library);
        mc_result SetLibrary(const library::Library::Shared& library);

    private:
        static constexpr int RemoteLibraryChanged = 1;

        void ProcessMessage(runtime::IMessage& message) override;
        void StartLogging(bool observe);

        mc_context& context;
        std::shared_ptr<runtime::IMessageQueue> queue;
        std::shared_ptr<library::LocalLibraryService> local;
        library::Library::Shared observedRemote;
        std::shared_ptr<audio::PlaybackDestination> playbackDestination;
        std::shared_ptr<CoreNotifications> notifications;
        std::unique_ptr<audio::LocalPlaybackService> playback;
        std::unique_ptr<plugin::PluginPlaybackRemotes> playbackRemotes;
        std::vector<std::weak_ptr<UriPlayer>> players;
        std::unique_ptr<MediaSession> mediaSession;
        api::Subscriptions<LibraryService::ConnectionState>::Connection remoteStateChanged;
        bool pluginsInitialized = false;
        bool ownsLogging = false;
        bool stopping = false;
    };
} } }
