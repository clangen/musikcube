#include <musikcore/plugin/playback-remote.hpp>
#include <musikcore/plugin/library.h>
#include <musikcore/plugin/indexer.h>
#include <musikcore/plugins.h>

#include <cstdio>
#include <cstdlib>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <atomic>
#ifndef _WIN32
#include <poll.h>
#include <unistd.h>
#endif

namespace {
    const mc_plugin_host* moduleHost = nullptr;
    std::thread::id moduleThread;
    /* record lifecycle calls where the test can read them after plugin unload. */
    void record(const char* text) noexcept {
        if (const char* path = std::getenv("MUSIKCORE_TEST_REMOTE_LOG")) {
            if (auto* file = std::fopen(path, "a")) {
#ifdef MUSIKCORE_TEST_REMOTE_PEER
                std::fputs("peer-", file);
#endif
                std::fputs(text, file);
                std::fclose(file);
            }
        }
    }

    /* a small remote that exercises the public C++ plugin helper. */
    class TestRemote {
    public:
        explicit TestRemote(const mc_plugin_services& services)
        : host(*services.playback)
        , dispatch(services.host->dispatch)
        , instanceDispatch(mc_plugin_dispatch_for_instance(&services, this))
        , library(*services.library)
        , indexer(services.indexer) {
            record("create\n");
            /* constructors cannot enqueue work before the host starts the remote. */
            this->preStartRejected = services.host == moduleHost && host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 0.5, Completed, this) ==
                MC_ERROR_CANCELLED;
            const auto* indexer = services.indexer;
            this->preStartRejected = this->preStartRejected && indexer && indexer->schedule_async &&
                !indexer->request_rescan &&
                indexer->schedule_async(indexer->context, MC_INDEXER_SCAN_LOCAL, nullptr, this) ==
                    MC_ERROR_INVALID_ARGUMENT &&
                indexer->schedule_async(indexer->context, static_cast<mc_indexer_scan>(MC_INDEXER_REBUILD + 1), Completed, this) ==
                    MC_ERROR_INVALID_ARGUMENT &&
                indexer->schedule_async(indexer->context, MC_INDEXER_SCAN_LOCAL, Completed, this) == MC_ERROR_CANCELLED;
        }
        ~TestRemote() { record("destroy\n"); }

        /* report volume changes so the test can verify real event delivery. */
        void Changed(const mc_plugin_playback_event& event) noexcept {
            this->CheckOwner();
            if (event.event == MC_PLAYBACK_CHANGED_VOLUME) {
                record("volume\n");
            }
        }
        void QueueChanged() noexcept { this->CheckOwner(); record("queue\n"); }

        /* record the order in which the engine owns this remote. */
        mc_result Start() {
            this->CheckOwner();
            record("start\n");
            if (!this->preStartRejected) {
                return MC_ERROR_PLUGIN;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_FAIL")) {
                const auto beforeDestroy = [](void* instance, void* data) -> mc_result {
                    CheckOwner();
                    if (instance != data) {
                        std::abort();
                    }
                    record("instance-post\n");
                    return MC_OK;
                };
                if (instanceDispatch.post_async(&instanceDispatch, beforeDestroy, this) != MC_OK) {
                    return MC_ERROR_PLUGIN;
                }
                const auto status = dispatch->post_async(dispatch->context, [](void*) -> mc_result {
                    CheckOwner();
                    record("startup-post\n");
                    return MC_OK;
                }, nullptr);
                return status == MC_OK ? MC_ERROR_IO : status;
            }
            /* the owner can provide the initial state before any change event. */
            if (host.read_state(host.context, InitialState, this) != MC_OK) {
                return MC_ERROR_PLUGIN;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_JOIN")) {
                static bool startedOnce = false;
                const bool replacement = std::exchange(startedOnce, true);
                this->worker = std::thread([this, replacement] {
                    const auto list = [] { return mc_plugins_list([](void*, const mc_plugin_info*) {}, nullptr); };
                    if (!replacement) {
                        /* The host restarts us without pumping. A call already waiting,
                           and another made before join returns, must both release us. */
                        if (list() == MC_ERROR_BUSY && list() == MC_ERROR_BUSY) record("join-released-worker\n");
                        return;
                    }
                    constexpr char id[] = "org.musikcube.test.playback-remote";
                    const auto reload = mc_plugin_apply_settings({id, sizeof(id) - 1});
                    if (reload == MC_ERROR_BUSY && list() == MC_OK) {
                        this->dispatch->post_async(this->dispatch->context, [](void*) -> mc_result {
                            record("worker-controls-restored\n");
                            return MC_OK;
                        }, nullptr);
                    }
                });
                return MC_OK;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_RELOAD")) {
                return dispatch->post_async(dispatch->context, [](void*) -> mc_result {
                    CheckOwner();
#ifdef MUSIKCORE_TEST_REMOTE_PEER
                    record("posted\n");
#else
                    record("reload-begin\n");
                    constexpr char other[] = "org.musikcube.test.playback-remote-peer";
                    const auto status = mc_plugin_apply_settings({other, sizeof(other) - 1});
                    record(status == MC_OK ? "reload-finished\n" : "reload-failed\n");
#endif
                    return MC_OK;
                }, nullptr);
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_POST")) {
                this->worker = std::thread([this] {
                    if (this->host.read_state(this->host.context, InitialState, this) != MC_OK) return;
                    const auto status = this->instanceDispatch.post_sync(&this->instanceDispatch, [](void* data, void*) -> mc_result {
                        auto& self = *static_cast<TestRemote*>(data);
                        self.CheckOwner();
                        return self.host.read_state(self.host.context, InitialState, &self);
                    }, nullptr);
                    if (status == MC_OK) {
                        this->instanceDispatch.post_async(&this->instanceDispatch, [](void*, void*) -> mc_result {
                            CheckOwner();
                            record("posted\n");
                            return MC_OK;
                        }, nullptr);
                    }
                });
                return MC_OK;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_INDEXER")) {
                return this->indexer->schedule_async(this->indexer->context, MC_INDEXER_SCAN_LOCAL, Completed, this);
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_ACCESS")) {
                /* queue access from a worker; the owner supplies a separate handle. */
                mc_result result = MC_ERROR_INTERNAL;
                std::thread worker([&] {
                    result = host.with_playback_async(host.context, PlaybackAccess, this);
                });
                worker.join();
                return result;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_LIBRARY")) {
                if (this->library.list_category_fields(nullptr, nullptr, LibraryFields, this) != MC_ERROR_INVALID_ARGUMENT ||
                    this->library.list_category_fields(this->library.context, nullptr, nullptr, this) != MC_ERROR_INVALID_ARGUMENT ||
                    this->library.delete_playlist(this->library.context, 0) != MC_ERROR_INVALID_ARGUMENT)
                {
                    return MC_ERROR_PLUGIN;
                }
                /* library work runs on a network worker and returns its fields inline. */
                mc_result result = MC_ERROR_INTERNAL;
                std::thread reader([&] {
                    result = this->library.list_category_fields(this->library.context, nullptr, LibraryFields, this);
                    if (result == MC_OK) {
                        result = this->library.delete_playlist(this->library.context, 999999);
                    }
                });
                reader.join();
                return result;
            }
#if !defined(_WIN32) && defined(MUSIKCORE_TEST_REMOTE_PEER)
            if (const char* readFd = std::getenv("MUSIKCORE_TEST_REMOTE_STARTFAIL_READ_FD")) {
                /* failed startup leaves a worker waiting for the first remote's completion. */
                const int fd = std::atoi(readFd);
                this->worker = std::thread([this, fd] {
                    {
                        std::lock_guard lock(this->mutex);
                        this->submitted = true;
                        this->changed.notify_all();
                    }
                    pollfd gate { fd, POLLIN, 0 };
                    char byte;
                    record(poll(&gate, 1, 5000) == 1 && read(fd, &byte, 1) == 1 ? "released\n" : "timeout\n");
                });
                std::unique_lock lock(this->mutex);
                if (!this->changed.wait_for(lock, std::chrono::seconds(5), [&] { return this->submitted; })) {
                    return MC_ERROR_INTERNAL;
                }
                return MC_ERROR_IO;
            }
#endif
#if !defined(_WIN32) && !defined(MUSIKCORE_TEST_REMOTE_PEER)
            if (const char* readFd = std::getenv("MUSIKCORE_TEST_REMOTE_READ_FD")) {
                /* this worker exits only after the other remote receives stop. */
                const int fd = std::atoi(readFd);
                this->worker = std::thread([this, fd] {
                    {
                        std::lock_guard lock(this->mutex);
                        this->submitted = true;
                        this->changed.notify_all();
                    }
                    pollfd gate { fd, POLLIN, 0 };
                    char byte;
                    record(poll(&gate, 1, 5000) == 1 && read(fd, &byte, 1) == 1 ? "released\n" : "timeout\n");
                });
                std::unique_lock lock(this->mutex);
                return this->changed.wait_for(lock, std::chrono::seconds(5), [&] { return this->submitted; })
                    ? MC_OK : MC_ERROR_INTERNAL;
            }
#endif
            const auto admission = host.control_async(host.context, static_cast<mc_playback_command>(MC_PLAYBACK_RESUME + 1), 0, Completed, this);
            if (admission != MC_ERROR_INVALID_ARGUMENT) {
                std::fprintf(stderr, "unknown playback command returned %d during admission\n", (int) admission);
                return MC_ERROR_PLUGIN;
            }
            /* invalid volume is rejected before the command reaches playback. */
            if (host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 2.0, Completed, this) !=
                MC_ERROR_INVALID_ARGUMENT)
            {
                return MC_ERROR_PLUGIN;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_RACE")) {
                /* keep submitting until stop closes admission, with a bounded queue. */
                this->raceMode = true;
                this->worker = std::thread([this] {
                    while (!this->stopping.load()) {
                        const auto before = this->finished.load();
                        const auto status = host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 0.42, Completed, this);
                        if (status == MC_OK) {
                            std::lock_guard lock(this->mutex);
                            ++this->accepted;
                            this->changed.notify_all();
                        }
                        else if (status == MC_ERROR_QUEUE_FULL) {
                            std::unique_lock lock(this->mutex);
                            if (!this->changed.wait_for(lock, std::chrono::seconds(5), [&] {
                                return this->stopping.load() || this->finished.load() != before;
                            })) {
                                std::fprintf(stderr, "remote queue full at deadline: accepted=%u completed=%u\n",
                                    this->accepted.load(), this->finished.load());
                                std::abort();
                            }
                        }
                        else if (status == MC_ERROR_CANCELLED) {
                            break;
                        }
                        else {
                            record("submit-error\n");
                            break;
                        }
                    }
                });
                std::unique_lock lock(this->mutex);
                return this->changed.wait_for(lock, std::chrono::seconds(5), [&] { return this->accepted.load() > 0; })
                    ? MC_OK : MC_ERROR_INTERNAL;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_FLOOD")) {
                /* the host must bound work submitted before the owner dispatches. */
                for (unsigned i = 0; i < MC_PLAYBACK_REMOTE_MAX_PENDING_COMMANDS; ++i) {
                    if (host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 0.42, Completed, this) != MC_OK) {
                        return MC_ERROR_PLUGIN;
                    }
                }
                const auto result = host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 0.42, Completed, this);
                record(result == MC_ERROR_QUEUE_FULL ? "full\n" : "error\n");
                return result == MC_ERROR_QUEUE_FULL ? MC_OK : MC_ERROR_PLUGIN;
            }
            if (std::getenv("MUSIKCORE_TEST_REMOTE_HOLD")) {
                /* the worker cannot exit until shutdown settles its command. */
                this->worker = std::thread([this] {
                    const auto status = host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 0.42, Completed, this);
                    std::unique_lock lock(this->mutex);
                    this->submitted = true;
                    this->submission = status;
                    this->changed.notify_all();
                    if (status == MC_OK && !this->changed.wait_for(lock, std::chrono::seconds(5), [&] {
                        return this->completed;
                    })) {
                        record("timeout\n");
                    }
                });
                std::unique_lock lock(this->mutex);
                if (!this->changed.wait_for(lock, std::chrono::seconds(5), [&] { return this->submitted; })) {
                    return MC_ERROR_INTERNAL;
                }
                return this->submission == MC_OK && std::getenv("MUSIKCORE_TEST_REMOTE_FAIL_AFTER_SUBMIT")
                    ? MC_ERROR_IO : this->submission;
            }
            /* submit from a worker so the host must marshal the command to playback's owner. */
            mc_result result = MC_ERROR_INTERNAL;
            std::thread worker([&] {
                result = host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 0.42, Completed, this);
            });
            worker.join();
            if (result == MC_OK && std::getenv("MUSIKCORE_TEST_REMOTE_DISCONNECT")) {
                /* simulate losing the client after the command was accepted. */
                record("disconnected\n");
            }
            return result;
        }
        void RequestStop() noexcept {
            this->CheckOwner();
            record("stop\n");
            {
                std::lock_guard lock(this->mutex);
                this->stopping.store(true);
                this->changed.notify_all();
            }
#if !defined(_WIN32) && defined(MUSIKCORE_TEST_REMOTE_PEER)
            if (const char* writeFd = std::getenv("MUSIKCORE_TEST_REMOTE_WRITE_FD")) {
                const char byte = 1;
                if (write(std::atoi(writeFd), &byte, 1) != 1) {
                    record("gate-error\n");
                }
            }
            if (const char* writeFd = std::getenv("MUSIKCORE_TEST_REMOTE_STARTFAIL_WAKE_FD")) {
                const char byte = 1;
                if (write(std::atoi(writeFd), &byte, 1) != 1) {
                    record("gate-error\n");
                }
            }
#endif
            /* once stopping begins, a late worker cannot publish another callback. */
            if (host.control_async(host.context, MC_PLAYBACK_SET_VOLUME, 0.5, Completed, this) != MC_ERROR_CANCELLED) {
                record("late-command-accepted\n");
            }
            if (this->indexer->schedule_async(this->indexer->context, MC_INDEXER_SCAN_LOCAL, Completed, this) !=
                MC_ERROR_CANCELLED)
            {
                record("late-indexer-accepted\n");
            }
        }
        mc_result Join() {
            this->CheckOwner();
            if (this->worker.joinable()) {
                this->worker.join();
            }
            if (this->raceMode) {
                if (this->accepted.load() != this->finished.load()) {
                    record("unsettled\n");
                    return MC_ERROR_PLUGIN;
                }
                record("settled\n");
            }
            record("join\n");
            return MC_OK;
        }

    private:
        /* handles are transferred on success and must be destroyed by the plugin. */
        static void MC_CALL PlaybackAccess(void* data, mc_result result, mc_playback* playback) {
            auto& self = *static_cast<TestRemote*>(data);
            self.CheckOwner();
            if (result == MC_ERROR_CANCELLED && !playback) {
                record("access-cancelled\n");
                return;
            }
            self.worker = std::thread([&self, playback, result]() mutable {
                mc_playback_state playbackState = MC_PLAYBACK_STATE_DEFAULT;
                const auto status = mc_playback_get_state(playback, &playbackState);
                mc_playback_destroy(&playback);
                /* report on dispatch so the host wakes after the worker finishes. */
                bool ok = result == MC_OK && status == MC_OK;
                self.dispatch->post_sync(self.dispatch->context, [](void* data) -> mc_result {
                    record(*static_cast<const bool*>(data) ? "access-ok\n" : "access-error\n");
                    return MC_OK;
                }, &ok);
            });
        }

        /* the callback receives views that are valid for this call only. */
        static void MC_CALL LibraryFields(mc_result result, const mc_string_view* fields,
            size_t count, const mc_error*, void*)
        {
            bool artist = false;
            for (size_t i = 0; i < count; ++i) {
                if (std::string_view(fields[i].data, fields[i].length) == "artist") {
                    artist = true;
                }
            }
            record(result == MC_OK && artist ? "library-fields\n" : "library-error\n");
        }

        /* the read is inline and provides a valid playback snapshot. */
        static void MC_CALL InitialState(void*, const mc_playback_state* playbackState, const mc_track_ref*) {
            record(playbackState && playbackState->struct_size == sizeof(*playbackState) ? "initial\n" : "invalid-state\n");
        }

        /* the host settles an accepted command before destroying this instance. */
        static void MC_CALL Completed(void* data, mc_result result) {
            auto& self = *static_cast<TestRemote*>(data);
            self.CheckOwner();
            if (self.raceMode) {
                ++self.finished;
                if (result == MC_OK && !self.runningReported.exchange(true)) {
                    record("running\n");
                }
            }
            else {
                record(result == MC_OK ? "command\n" : result == MC_ERROR_CANCELLED ? "cancelled\n" : "error\n");
            }
            std::lock_guard lock(self.mutex);
            self.completed = true;
            self.changed.notify_all();
        }

        /* a callback on a worker would race teardown and break the SDK contract. */
        static void CheckOwner() noexcept {
            if (std::this_thread::get_id() != moduleThread) {
                record("wrong-thread\n");
            }
        }

        const mc_plugin_playback_service& host;
        const mc_dispatch* dispatch;
        mc_plugin_dispatch instanceDispatch;
        const mc_plugin_library_service& library;
        const mc_plugin_indexer_service* indexer;
        std::thread worker;
        std::mutex mutex;
        std::condition_variable changed;
        mc_result submission { MC_ERROR_INTERNAL };
        bool submitted { false };
        bool completed { false };
        bool preStartRejected { false };
        bool raceMode { false };
        std::atomic<bool> stopping { false };
        std::atomic<unsigned> accepted { 0 };
        std::atomic<unsigned> finished { 0 };
        std::atomic<bool> runningReported { false };

    };

    mc_result MC_CALL initialize(const mc_plugin_host* host, void**, mc_error**) {
        moduleHost = host;
        moduleThread = std::this_thread::get_id();
        if (std::getenv("MUSIKCORE_TEST_MODULE_FAIL")) {
            host->dispatch->post_async(host->dispatch->context, [](void*) -> mc_result {
                record("module-post\n");
                return MC_OK;
            }, nullptr);
            return MC_ERROR_PLUGIN;
        }
        if (std::getenv("MUSIKCORE_TEST_REMOTE_THROW") || std::getenv("MUSIKCORE_TEST_REMOTE_THROW_START")) {
            /* a broken plugin publishes an uncertain instance and throws across C. */
            static const mc_playback_remote_vtable methods {
                sizeof(mc_playback_remote_vtable),
                [](void*) { std::fputs("unsafe-destroy\n", stderr); },
                [](void*, const mc_plugin_playback_event*) {},
                [](void*) {},
                [](void*, mc_error**) -> mc_result { throw std::runtime_error("foreign start threw"); },
                [](void*) { std::fputs("unsafe-stop\n", stderr); },
                [](void*, mc_error**) -> mc_result { return MC_OK; },
            };
            static const mc_playback_remote_factory factory {
                sizeof(mc_playback_remote_factory), nullptr, &methods,
                [](void*, const mc_plugin_services*, void** out, mc_error**) -> mc_result {
                    *out = reinterpret_cast<void*>(1);
                    if (std::getenv("MUSIKCORE_TEST_REMOTE_THROW")) {
                        throw std::runtime_error("foreign factory threw");
                    }
                    return MC_OK;
                },
            };
            return musik::core::plugin::RegisterPlaybackRemote(*host, factory);
        }
        return musik::core::plugin::RegisterPlaybackRemote<TestRemote>(*host);
    }

    void MC_CALL shutdown(void*) { record("unload\n"); }
}

extern "C" MC_PLUGIN_API mc_result MC_CALL mc_plugin_get_api(
    uint32_t version, const mc_plugin_host* host, mc_plugin_api* plugin, mc_error** error)
{
    const auto status = mc_plugin_host_validate(version, host, plugin, error);
    if (status != MC_OK) {
        return status;
    }
    *plugin = MC_PLUGIN_API_DEFAULT;
#ifdef MUSIKCORE_TEST_REMOTE_PEER
    plugin->id = { "org.musikcube.test.playback-remote-peer", sizeof("org.musikcube.test.playback-remote-peer") - 1 };
#else
    plugin->id = { "org.musikcube.test.playback-remote", sizeof("org.musikcube.test.playback-remote") - 1 };
#endif
    plugin->name = { "Playback remote fixture", sizeof("Playback remote fixture") - 1 };
    plugin->version = { "1", 1 };
    plugin->initialize = initialize;
    plugin->shutdown = shutdown;
    return MC_OK;
}
