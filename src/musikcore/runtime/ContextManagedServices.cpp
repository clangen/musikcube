#include <musikcore/audio/PlaybackDestination.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/api-impl/sdk/playback-handles.h>
#include <musikcore/api-impl/sdk/playback-events.h>
#include <musikcore/api-impl/sdk/request.h>
#include <musikcore/api-impl/sdk/player-handle.h>
#include <musikcore/api-impl/sdk/media-session.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/common/Contract.h>

#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/audio/Visualizer.h>
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/api-impl/plugin/PluginPlaybackRemotes.h>
#include <musikcore/message-queue.hpp>
#include <musikcore/debug.h>
#include <musikcore/support/Messages.h>

#include <musikcore/api-impl/sdk/context-internal.h>
#include <musikcore/runtime/Dispatcher.h>
#include <stdexcept>
#include <system_error>

namespace musik { namespace core { namespace ffi {
    /* Owns text until dispatcher delivery. Copyable and movable. */
    class LogRecord final : public runtime::Message {
    public:
        LogRecord(mc_log_level level, const std::string& tag, const std::string& text)
            : runtime::Message(nullptr, message::LogRecord, 0, 0), level(level), tag(tag), text(text) {}

        void Deliver(mc_log_fn callback, void* data) const {
            exception_barrier(nullptr, [&] {
                callback(data, this->level, { this->tag.data(), this->tag.size() },
                    { this->text.data(), this->text.size() });
                return MC_OK;
            });
        }

    private:
        mc_log_level level;
        std::string tag;
        std::string text;
    };

    /* Borrows a queue that outlives the logging thread. */
    class DispatchLogBackend final : public debug::IBackend {
    public:
        explicit DispatchLogBackend(runtime::IMessageQueue& queue) : queue(queue) {}

        void verbose(const std::string& tag, const std::string& text) override {
            this->Post(MC_LOG_VERBOSE, tag, text);
        }

        void info(const std::string& tag, const std::string& text) override {
            this->Post(MC_LOG_INFO, tag, text);
        }

        void warning(const std::string& tag, const std::string& text) override {
            this->Post(MC_LOG_WARNING, tag, text);
        }

        void error(const std::string& tag, const std::string& text) override {
            this->Post(MC_LOG_ERROR, tag, text);
        }

    private:
        void Post(mc_log_level level, const std::string& tag, const std::string& text) {
            exception_barrier(nullptr, [&] {
                this->queue.Broadcast(std::make_shared<LogRecord>(level, tag, text));
                return MC_OK;
            });
        }

        runtime::IMessageQueue& queue;
    };

    /* Borrows the context for the lifetime of its runtime broadcasts. Neither copyable nor movable. */
    class CoreNotifications final : public runtime::IMessageTarget {
    public:
        CoreNotifications(mc_context& context, mc_log_fn log, void* logData)
        : context(context), log(log), logData(logData) {}
        CoreNotifications(const CoreNotifications&) = delete;
        CoreNotifications(CoreNotifications&&) = delete;

        CoreNotifications& operator=(const CoreNotifications&) = delete;
        CoreNotifications& operator=(CoreNotifications&&) = delete;

        void ProcessMessage(runtime::IMessage& input) override {
            switch (input.Type()) {
                case message::LogRecord:
                    if (this->log) {
                        static_cast<const LogRecord&>(input).Deliver(this->log, this->logData);
                    }
                    return;
                case message::EqualizerUpdated:
                    publish_equalizer_event(this->context);
                    return;
                default:
                    break;
            }
        }

    private:
        mc_context& context;
        const mc_log_fn log;
        void* const logData;
    };

    /* Constructs services on the context thread and stops their producers before teardown. */
    class ContextManagedServices final : public ContextRuntime, private runtime::IMessageTarget {
    public:
        ~ContextManagedServices() override {
            try {
                this->Stop();
            }
            catch (...) {
                musik::contract::Assert(false, "managed services failed to stop before destruction");
            }
        }

        void Start(mc_context& context, const std::string& pluginDirectory,
            mc_services services, uint32_t flags, mc_log_fn log, void* logData) override
        {
            this->context = &context;
            this->queue = context.mainDispatcher->Queue();
            this->queue->Register(this);
            this->notifications = std::make_shared<CoreNotifications>(context, log, logData);
            this->queue->RegisterForBroadcasts(this->notifications);
            if (flags & MC_CONTEXT_ENABLE_LOGGING) {
                this->StartLogging(log != nullptr);
            }

            /* provider discovery precedes indexer and decoder creation. */
            if (services & MC_SERVICE_PLUGINS) {
                /* only session initialization needs plugin rollback. discovery
                rejection must not initialize the default registry during cleanup. */
                this->pluginsInitialized = true;
                musik::core::plugin::Initialize(pluginDirectory, context.mainDispatcher);
            }
            if (services & MC_SERVICE_LIBRARY) {
                this->local = context.localLibraries.OpenDefault();
                context.defaultLocalLibrary = CreateLibrary(this->local);
                publish_library_selection(context, context.defaultLocalLibrary,
                    CaptureLibraryStatus(this->local, this->local->IsConfigured()), true);
            }
            if (services & MC_SERVICE_PLAYBACK) {
                this->playback = std::make_unique<audio::LocalPlaybackService>(*this->queue, this->local);
                this->playback->Initialize();
            }
            this->playbackDestination = std::make_shared<audio::PlaybackDestination>(this->queue, this->playback.get());
            if (services & MC_SERVICE_INDEXER) {
                /* automatic scans must see fully constructed libraries, provider
                bindings, and event subscriptions before their workers start. */
                this->local->ResumePendingMigrationScan();
            }

            if (this->playback) {
                this->playbackRemotes = std::make_unique<plugin::PluginPlaybackRemotes>(context, this->local,
                    *this->playback);
                musik::core::plugin::BindPluginPlaybackRemotes(*this->playbackRemotes);
            }
        }

        void ProcessMessage(runtime::IMessage&) override {
            if (!this->observedRemote) {
                return;
            }
            const auto& service = this->observedRemote->Service();
            auto status = CaptureLibraryStatus(service, true);
            const auto connected = this->observedRemote->Matches(service.get());
            if (!connected && status.state == MC_LIBRARY_CONNECTED) {
                /* a different database on this session needs an explicit selection. */
                status.state = MC_LIBRARY_DISCONNECTED;
            }
            if (connected && this->playback) {
                this->playback->RestoreSession(this->observedRemote);
            }
            publish_library_selection(*this->context, connected ? this->observedRemote : nullptr,
                std::move(status), false);
        }

        mc_result CreatePlayer(mc_player** out) override {
            if (!this->pluginsInitialized) {
                return MC_ERROR_UNSUPPORTED;
            }
            /* allocate the registry slot before publishing an owned handle. */
            this->players.erase(std::remove_if(this->players.begin(), this->players.end(),
                [](const auto& player) { return player.expired(); }), this->players.end());
            auto session = std::make_shared<ffi::UriPlayer>(this->queue);
            auto handle = std::make_unique<mc_player>(mc_player { this->context->mainDispatcher, session });
            this->players.emplace_back(session);
            *out = handle.release();
            return MC_OK;
        }

        mc_result CreateMediaStream(const char* uri, mc_media_open_flags flags,
            mc_media_stream** output, mc_error** error) override
        {
            if (!this->pluginsInitialized) {
                return MC_ERROR_UNSUPPORTED;
            }
            if (!this->mediaSession) {
                this->mediaSession = std::make_unique<MediaSession>(
                    musik::core::plugin::Media(), musik::core::plugin::AudioScratch());
            }
            return this->mediaSession->CreateStream(uri, flags, output, error);
        }

        mc_result OpenPlayback(mc_playback** out) override {
            return mc_playback::Open(*this->context, this->playbackDestination, out);
        }

        void RestorePlaybackSource(const library::Library::Shared& source) override {
            if (this->playback) {
                this->playback->RestoreSession(source);
            }
        }

        mc_result ConfigurePlaybackDestination(mc_playback_destination destination, const library::Library::Shared& library) override {
            if (destination == MC_PLAYBACK_DESTINATION_LOCAL) {
                return this->playbackDestination->SelectLocal();
            }
            if (!library || library->Kind() != LibraryService::Type::Remote) {
                return MC_ERROR_NOT_FOUND;
            }
            const auto server = std::static_pointer_cast<library::RemoteLibraryService>(library->Service());
            if (!library->Matches(server.get())) {
                return MC_ERROR_STALE_SNAPSHOT;
            }
            return this->playbackDestination->SelectRemote(server);
        }

        void Stop() override {
            if (this->pluginsInitialized) {
                musik::core::plugin::ValidateShutdown();
            }
            if (this->stopping) {
                return;
            }
            this->stopping = true;

            if (this->mediaSession) {
                this->mediaSession->Shutdown();
                this->mediaSession.reset();
            }
            if (this->playbackRemotes) {
                musik::core::plugin::UnbindPluginPlaybackRemotes();
                this->playbackRemotes.reset();
            }
            for (auto& weak : this->players) {
                if (const auto player = weak.lock()) {
                    player->Shutdown();
                }
            }
            this->players.clear();
            if (this->local && this->local->Indexer()) {
                this->local->Indexer()->Shutdown();
            }
            this->remoteStateChanged.Reset();
            this->observedRemote.reset();
            this->playbackDestination.reset();
            if (this->queue) {
                this->queue->Unregister(this);
            }
            if (this->notifications) {
                this->queue->UnregisterForBroadcasts(this->notifications.get());
                this->notifications.reset();
            }
            /* stop players while provider services and libraries remain available. */
            if (this->playback) {
                this->playback->Shutdown();
            }

            if (this->pluginsInitialized) {
                /* visualizer APIs can acquire providers without Playback. retire
                their cache for every provider session, after any player workers. */
                musik::core::audio::vis::Shutdown();
            }
            /* release output instances while their plugin tables are still mapped. */
            this->playback.reset();
            this->context->localLibraries.Shutdown(this->local.get());
            if (this->pluginsInitialized) {
                musik::core::plugin::Shutdown();
                this->pluginsInitialized = false;
            }
            if (this->local) {
                this->local->Close();
                this->local.reset();
            }

            if (this->ownsLogging) {
                musik::debug::Shutdown();
                this->ownsLogging = false;
            }
        }

        mc_result SetLibrary(const library::Library::Shared& library) override {
            const auto& service = library->Service();
            if (!service) {
                return MC_ERROR_UNSUPPORTED;
            }
            if (context_library(*this->context) == library) {
                return library->Matches(service.get()) ? MC_OK : MC_ERROR_NOT_FOUND;
            }

            /* only a remote session can disconnect and replace its database. */
            decltype(this->remoteStateChanged) observer;
            if (library->Kind() == LibraryService::Type::Remote) {
                observer = service->ConnectionStateChanged.Subscribe([this](auto) {
                    this->queue->Post(runtime::Message::Create(this, RemoteLibraryChanged));
                });
                if (!library->Matches(service.get())) {
                    return MC_ERROR_NOT_FOUND;
                }
                this->RestorePlaybackSource(library);
            }
            this->observedRemote = library->Kind() == LibraryService::Type::Remote ? library : nullptr;
            this->remoteStateChanged = std::move(observer);
            return publish_library_selection(*this->context, library, CaptureLibraryStatus(service, true), true);
        }

    private:
        static constexpr int RemoteLibraryChanged = 1;

        void StartLogging(bool observe) {
            std::vector<std::unique_ptr<debug::IBackend>> backends;
            backends.push_back(std::make_unique<debug::SimpleFileBackend>());
            if (observe) {
                backends.push_back(std::make_unique<DispatchLogBackend>(*this->queue));
            }

            this->ownsLogging = debug::TryStart(std::move(backends));
        }

        std::shared_ptr<runtime::IMessageQueue> queue;
        std::shared_ptr<library::LocalLibraryService> local;
        library::Library::Shared observedRemote;
        std::shared_ptr<audio::PlaybackDestination> playbackDestination;
        std::shared_ptr<CoreNotifications> notifications;
        mc_context* context = nullptr;
        std::unique_ptr<audio::LocalPlaybackService> playback;
        std::unique_ptr<plugin::PluginPlaybackRemotes> playbackRemotes;
        std::vector<std::weak_ptr<ffi::UriPlayer>> players;
        std::unique_ptr<MediaSession> mediaSession;
        api::Subscriptions<LibraryService::ConnectionState>::Connection remoteStateChanged;
        bool pluginsInitialized = false;
        bool ownsLogging = false;
        bool stopping = false;
    };

    std::unique_ptr<ContextRuntime> make_context_runtime() {
        return std::make_unique<ContextManagedServices>();
    }
} } }
