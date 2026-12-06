#include <musikcore/audio/PlaybackDestination.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/api-impl/sdk/playback-handles.h>
#include <musikcore/api-impl/sdk/playback-events.h>
#include <musikcore/api-impl/sdk/request.h>
#include <musikcore/api-impl/sdk/player-handle.h>
#include <musikcore/api-impl/sdk/media-session.h>
#include <musikcore/api-impl/common/error.h>

#include <musikcore/audio/LocalPlaybackService.h>
#include <musikcore/audio/Visualizer.h>
#include <musikcore/library/LibraryServices.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/api-impl/plugin/PluginPlaybackRemotes.h>
#include <musikcore/message-queue.hpp>
#include <musikcore/debug.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Messages.h>

#include <condition_variable>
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
        explicit DispatchLogBackend(runtime::MessageQueue& queue) : queue(queue) {}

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

        runtime::MessageQueue& queue;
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
            mc_playlist_event event;
            switch (input.Type()) {
                case message::LogRecord:
                    if (this->log) {
                        static_cast<const LogRecord&>(input).Deliver(this->log, this->logData);
                    }
                    return;
                case message::EqualizerUpdated:
                    publish_equalizer_event(this->context);
                    return;
                case message::PlaylistModified:
                    event = MC_PLAYLIST_CONTENTS_CHANGED;
                    break;
                case message::PlaylistCreated:
                    event = MC_PLAYLIST_CREATED;
                    break;
                case message::PlaylistRenamed:
                    event = MC_PLAYLIST_RENAMED;
                    break;
                case message::PlaylistDeleted:
                    event = MC_PLAYLIST_DELETED;
                    break;
                default:
                    return;
            }

            publish_playlist_event(this->context, event, input.UserData1());
        }

    private:
        mc_context& context;
        const mc_log_fn log;
        void* const logData;
    };

    /* Owns the core queue and its readiness thread. Neither copyable nor movable. */
    class ContextManagedServices final : public ContextRuntime, private runtime::IMessageTarget {
    public:
        ~ContextManagedServices() override {
            try {
                this->Stop();
            }
            catch (...) {
                /* explicit shutdown reports failure; destruction must not throw. */
            }
        }

        void Start(mc_context& context, const std::string& pluginDirectory,
            mc_services services, uint32_t flags, mc_log_fn log, void* logData) override
        {
            this->context = &context;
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
                musik::core::plugin::Initialize(pluginDirectory, &context);
            }
            if (services & MC_SERVICE_LIBRARY) {
                this->librariesInitialized = true;
                /* suppress implicit network startup before the factory constructs its
                remote, rather than selecting local after Connect already ran. */
                musik::core::library::Initialize(this->queue,
                    (services & MC_SERVICE_INDEXER) != 0, !(flags & MC_CONTEXT_START_LOCAL));
                this->local = musik::core::library::DefaultLocalService();
                this->remote = std::static_pointer_cast<library::RemoteLibraryService>(musik::core::library::DefaultRemoteService());
                this->indexer = this->local->Indexer();

                const auto prefs = Settings::ForComponent(prefs::components::Settings);
                const auto libraryType = prefs->GetInt(prefs::keys::LibraryType, static_cast<int>(LibraryService::Type::Local));
                const bool selectRemote = !(flags & MC_CONTEXT_START_LOCAL) &&
                    libraryType == static_cast<int>(LibraryService::Type::Remote);
                this->active = selectRemote ? LibraryService::Shared(this->remote) : this->local;
                this->remoteStateChanged = this->remote->ConnectionStateChanged.Subscribe([this](auto state) {
                    this->OnRemoteStateChanged(state);
                });
            }
            if (services & MC_SERVICE_PLAYBACK) {
                this->playback = std::make_unique<audio::LocalPlaybackService>(*this->queue, this->active);
            }
            if (this->indexer) {
                this->indexStarted = this->indexer->Started.Subscribe([this] { this->OnIndexStarted(); });
                this->indexProgress = this->indexer->Progress.Subscribe([this](int updates) { this->OnIndexProgress(updates); });
                this->indexFinished = this->indexer->Finished.Subscribe([this](int updates) { this->OnIndexFinished(updates); });
                this->indexCancelled = this->indexer->Cancelled.Subscribe([this](int updates) {
                    publish_indexer_event(*this->context, MC_INDEXER_CANCELLED, updates);
                });
            }
            if (this->active) {
                this->PublishSelection(true);
            }

            /* metadata and optional scanner bindings use the local library. */
            if (this->pluginsInitialized) {
                musik::core::plugin::BindServices(this->queue.get());
            }
            if (this->playback && !this->playback->Initialize()) {
                throw std::system_error(std::make_error_code(std::errc::io_error), "Could not restore playback context");
            }
            this->playbackDestination = std::make_shared<audio::PlaybackDestination>(this->queue, this->playback.get());
            if (this->indexer) {
                /* automatic scans must see fully constructed libraries, provider
                bindings, and event subscriptions before their workers start. */
                std::static_pointer_cast<library::LocalLibraryService>(this->local)->ResumePendingMigrationScan();
            }

            if (this->playback) {
                this->playbackRemotes = std::make_unique<plugin::PluginPlaybackRemotes>(context, this->local,
                    *this->playback, *this->queue);
                musik::core::plugin::BindPluginPlaybackRemotes(*this->playbackRemotes);
            }

            this->notifier = std::thread([this, &context] {
                std::unique_lock lock(this->mutex);
                while (!this->stopping.load()) {
                    const auto before = this->dispatches;

                    /* Only the host drains the queue. Wait for that dispatch
                       before signaling readiness again. */
                    lock.unlock();
                    if (!this->queue->WaitForReady(this->stopping)) {
                        return;
                    }
                    wake_context(context);
                    lock.lock();
                    this->changed.wait(lock, [&] {
                        return this->stopping.load() || this->dispatches != before;
                    });
                }
            });
        }

        void Dispatch() override {
            this->queue->Dispatch();
        }

        void ProcessMessage(runtime::IMessage& message) override {
            if (this->explicitLibrary && !this->explicitInvalid &&
                !this->explicitLibrary->Matches(this->active.get()))
            {
                /* A reconnect cannot rebind the selected handle to the new connection. */
                this->explicitInvalid = true;
                if (this->playback) {
                    this->playback->InvalidateDisconnectedLibrary();
                }
                auto status = CaptureLibraryStatus(this->active);
                status.state = MC_LIBRARY_DISCONNECTED;
                publish_library_selection(*this->context, nullptr, std::move(status), false);
            }
        }

        void AcknowledgeDispatch() override {
            std::lock_guard lock(this->mutex);
            ++this->dispatches;
            this->changed.notify_all();
        }

        mc_result CreatePlayer(mc_player** out) override {
            if (!this->pluginsInitialized) {
                return MC_ERROR_UNSUPPORTED;
            }
            /* allocate the registry slot before publishing an owned handle. */
            this->players.erase(std::remove_if(this->players.begin(), this->players.end(),
                [](const auto& player) { return player.expired(); }), this->players.end());
            auto session = std::make_shared<ffi::UriPlayer>(this->queue);
            auto handle = std::make_unique<mc_player>(mc_player { session });
            this->players.emplace_back(session);
            *out = handle.release();
            return MC_OK;
        }

        mc_result CreateMediaStream(mc_string_view uri, mc_media_open_flags flags,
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

        mc_result ConfigurePlaybackDestination(mc_playback_destination destination, const library::Library::Shared& library) override {
            if (destination == MC_PLAYBACK_DESTINATION_LOCAL) {
                const auto status = this->playbackDestination->SelectLocal();
                if (status == MC_OK) {
                    this->playback->UseLibraryForNewTracks(this->active);
                }
                return status;
            }
            /* an explicit remote remains the requested server after disconnect.
            its old connection version must never redirect a command to the default server. */
            const auto& origin = library ? library : this->explicitLibrary;
            const auto attached = origin && origin->Kind() == LibraryService::Type::Remote
                ? std::static_pointer_cast<library::RemoteLibraryService>(origin->Service()) : nullptr;
            const auto server = attached ? attached : this->remote;
            if (!server || !server->IsConfigured()) {
                return MC_ERROR_NOT_FOUND;
            }
            if (attached && !origin->Matches(server.get())) {
                return MC_ERROR_STALE_SNAPSHOT;
            }
            const auto status = this->playbackDestination->SelectRemote(server);
            if (status == MC_OK && this->playback) {
                this->playback->UseLibraryForNewTracks(this->local);
            }
            if (status == MC_OK && !attached &&
                server->WebSocketClient().ConnectionState() == net::WebSocketClient::State::Disconnected)
            {
                server->Connect();
            }
            return status;
        }

        mc_result ReconnectRemote() override {
            if (!this->remote || this->explicitLibrary) {
                return MC_ERROR_UNSUPPORTED;
            }
            this->remote->Disconnect();
            this->remote->Connect();
            return MC_OK;
        }

        mc_result IndexerState(mc_indexer_state* state) const override {
            if (!this->indexer) { return MC_ERROR_UNSUPPORTED; }
            *state = static_cast<mc_indexer_state>(this->indexer->GetState());
            return MC_OK;
        }

        mc_result IndexerPaths(mc_indexer_paths_fn callback, void* data) override {
            if (!this->indexer) { return MC_ERROR_UNSUPPORTED; }
            std::vector<std::string> paths;
            this->indexer->GetPaths(paths);
            std::vector<mc_string_view> views;
            views.reserve(paths.size());
            for (const auto& path : paths) {
                views.push_back({ .data = path.data(), .length = path.size(), });
            }
            callback(data, views.data(), views.size());
            return MC_OK;
        }

        mc_result AddIndexerPath(std::string path) override {
            if (!this->indexer) { return MC_ERROR_UNSUPPORTED; }
            this->indexer->AddPath(path);
            return MC_OK;
        }

        mc_result RemoveIndexerPath(std::string path) override {
            if (!this->indexer) { return MC_ERROR_UNSUPPORTED; }
            this->indexer->RemovePath(path);
            return MC_OK;
        }

        mc_result ScheduleIndexer(mc_indexer_scan scan) override {
            if (!this->indexer) { return MC_ERROR_UNSUPPORTED; }
            this->indexer->Schedule(static_cast<Indexer::SyncType>(scan));
            return MC_OK;
        }

        mc_result CancelIndexer() override {
            if (!this->indexer) { return MC_ERROR_UNSUPPORTED; }
            this->indexer->Cancel();
            return MC_OK;
        }

        void Stop() override {
            musik::core::plugin::ValidateShutdown();
            {
                std::lock_guard lock(this->mutex);
                if (this->stopping.exchange(true)) {
                    return;
                }
                this->changed.notify_all();
            }
            this->queue->WakeWaiters();
            if (this->notifier.joinable()) {
                this->notifier.join();
            }

            bool failure = false;
            if (this->mediaSession) {
                this->mediaSession->Shutdown();
                this->mediaSession.reset();
            }
            musik::core::plugin::UnbindPluginPlaybackRemotes();
            this->playbackRemotes.reset();
            for (auto& weak : this->players) {
                if (const auto player = weak.lock()) {
                    Cleanup([&] { player->Shutdown(); }, failure);
                }
            }
            this->players.clear();
            if (this->indexer) {
                Cleanup([&] { this->indexer->Shutdown(); }, failure);
                this->indexStarted.Reset();
                this->indexProgress.Reset();
                this->indexFinished.Reset();
                this->indexCancelled.Reset();
                this->indexer = nullptr;
            }
            this->remoteStateChanged.Reset();
            this->explicitStateChanged.Reset();
            this->playbackDestination.reset();
            this->queue->Unregister(this);
            if (this->notifications) {
                this->queue->UnregisterForBroadcasts(this->notifications.get());
                this->notifications.reset();
            }
            /* stop players while provider services and libraries remain available. */
            if (this->playback) {
                Cleanup([&] { this->playback->Shutdown(); }, failure);
            }

            if (this->pluginsInitialized) {
                /* visualizer APIs can acquire providers without Playback. retire
                their cache for every provider session, after any player workers. */
                Cleanup([] { musik::core::audio::vis::Shutdown(); }, failure);
                Cleanup([] { musik::core::plugin::UnbindServices(); }, failure);
                /* transports own C output instances; release them while their
                plugin tables are still mapped, after server users have stopped. */
                Cleanup([&] { this->playback.reset(); }, failure);
                this->pluginsInitialized = false;
                Cleanup([] { musik::core::plugin::Shutdown(); }, failure);
            }
            Cleanup([&] { this->playback.reset(); }, failure);
            if (this->librariesInitialized) {
                this->librariesInitialized = false;
                Cleanup([] { musik::core::library::Shutdown(); }, failure);
            }
            Cleanup([&] { this->queue->Close(); }, failure);

            if (this->ownsLogging) {
                this->ownsLogging = false;
                Cleanup([] { debug::Shutdown(); }, failure);
            }
            if (failure) {
                throw std::runtime_error("Managed runtime shutdown failed");
            }
        }

        mc_result SelectLibrary(mc_library_kind kind) override {
            if (!this->local) {
                return MC_ERROR_UNSUPPORTED;
            }
            const LibraryService::Shared selected = kind == MC_LIBRARY_LOCAL ? this->local : this->remote;
            const bool changed = this->active != selected || this->explicitLibrary;
            this->explicitStateChanged.Reset();
            this->explicitLibrary.reset();
            if (changed) {
                this->SwitchLibrary(selected);
                this->PublishSelection(true);
            }

            Settings::ForComponent(prefs::components::Settings)
                ->SetInt(prefs::keys::LibraryType, static_cast<int>(selected->GetType()));

            /* a local-only startup has never connected this remote. selection is
            the explicit opt-in, and must not restart an already pending connection. */
            if (kind == MC_LIBRARY_REMOTE &&
                this->remote->WebSocketClient().ConnectionState() == library::RemoteLibraryService::Client::State::Disconnected)
            {
                this->remote->Connect();
            }
            return MC_OK;
        }

        mc_result SelectLibrary(const std::shared_ptr<const musik::core::library::Library>& library) override {
            const auto& origin = library;
            if (!origin || !origin->Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            auto selected = origin->Service();
            if (this->explicitLibrary == library && !this->explicitInvalid) {
                return origin->Matches(selected.get()) ? MC_OK : MC_ERROR_NOT_FOUND;
            }

            /* Explicit sessions have their own message pump. The host dispatcher
               owns playback invalidation and library selection callbacks. */
            auto observer = selected->ConnectionStateChanged.Subscribe([this](auto) {
                this->queue->Post(runtime::Message::Create(this, ExplicitLibraryChanged));
            });
            if (!origin->Matches(selected.get())) {
                return MC_ERROR_NOT_FOUND;
            }
            this->SwitchLibrary(std::move(selected));
            this->explicitLibrary = library;
            this->explicitInvalid = false;
            this->explicitStateChanged = std::move(observer);
            return publish_library_selection(*this->context, library, CaptureLibraryStatus(this->active), true);
        }

    private:
        static constexpr int ExplicitLibraryChanged = 1;
        std::shared_ptr<audio::PlaybackDestination> playbackDestination;

        void SwitchLibrary(LibraryService::Shared selected) {
            if (this->playback && this->playbackDestination->Service() == this->playback.get()) {
                this->playback->InvalidateDisconnectedLibrary();
                this->playback->SelectLibrary(selected);
            }
            this->active = std::move(selected);
        }

        /* record failures without retaining provider-defined exception objects. */
        template<typename Work>
        static void Cleanup(Work&& work, bool& failure) noexcept {
            try {
                work();
            }
            catch (...) {
                failure = true;
            }
        }

        void StartLogging(bool observe) {
            std::vector<std::unique_ptr<debug::IBackend>> backends;
            backends.push_back(std::make_unique<debug::SimpleFileBackend>());
            if (observe) {
                backends.push_back(std::make_unique<DispatchLogBackend>(*this->queue));
            }

            this->ownsLogging = debug::TryStart(std::move(backends));
        }

        void PublishSelection(bool selectionChanged) {
            auto status = CaptureLibraryStatus(this->active);
            auto identity = status.state == MC_LIBRARY_CONNECTED ? CreateLibrary(this->active) : nullptr;
            publish_library_selection(*this->context, std::move(identity), std::move(status), selectionChanged);
        }

        void OnRemoteStateChanged(LibraryService::ConnectionState) {
            if (!this->explicitLibrary && this->active == this->remote) {
                if (this->playback) {
                    this->playback->InvalidateDisconnectedLibrary();
                }
                this->PublishSelection(false);
            }
        }

        void OnIndexStarted() {
            publish_indexer_event(*this->context, MC_INDEXER_STARTED, 0);
        }

        void OnIndexProgress(int updates) {
            publish_indexer_event(*this->context, MC_INDEXER_PROGRESS, updates);
        }

        void OnIndexFinished(int updates) {
            publish_indexer_event(*this->context, MC_INDEXER_FINISHED, updates);
        }

        const std::shared_ptr<runtime::MessageQueue> queue = std::make_shared<runtime::MessageQueue>();
        LibraryService::Shared local;
        std::shared_ptr<library::RemoteLibraryService> remote;
        LibraryService::Shared active;
        std::shared_ptr<const musik::core::library::Library> explicitLibrary;
        bool explicitInvalid = false;
        std::shared_ptr<CoreNotifications> notifications;
        mc_context* context = nullptr;
        std::unique_ptr<audio::LocalPlaybackService> playback;
        std::unique_ptr<plugin::PluginPlaybackRemotes> playbackRemotes;
        std::vector<std::weak_ptr<ffi::UriPlayer>> players;
        std::unique_ptr<MediaSession> mediaSession;
        std::mutex mutex;
        std::condition_variable changed;
        uint64_t dispatches = 0;
        Indexer* indexer = nullptr;
        api::Subscriptions<LibraryService::ConnectionState>::Connection remoteStateChanged;
        api::Subscriptions<LibraryService::ConnectionState>::Connection explicitStateChanged;
        api::Subscriptions<>::Connection indexStarted;
        api::Subscriptions<int>::Connection indexProgress;
        api::Subscriptions<int>::Connection indexFinished;
        api::Subscriptions<int>::Connection indexCancelled;
        bool pluginsInitialized = false;
        bool librariesInitialized = false;
        bool ownsLogging = false;
        std::atomic<bool> stopping { false };
        std::thread notifier;
    };

    std::unique_ptr<ContextRuntime> make_context_runtime() {
        return std::make_unique<ContextManagedServices>();
    }
} } }
