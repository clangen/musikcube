#ifndef MUSIKCORE_CONTEXT_HPP
#define MUSIKCORE_CONTEXT_HPP

#include <musikcore/context.h>

#include <cstdio>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <optional>
#include <string>
#include <string_view>

namespace musik { namespace core { namespace api {

    /* Owns a selection snapshot and its diagnostic strings. Copyable and movable. */
    struct LibraryStatus {
        mc_library_kind kind = MC_LIBRARY_NONE;
        mc_library_connection_state state = MC_LIBRARY_DISCONNECTED;
        mc_library_connection_error error = MC_LIBRARY_CONNECTION_OK;
        bool configured = false;
        std::string endpoint;
        std::string serverVersion;
    };

    class Library;
    class Playback;
    /* Adapt a C string view for C++ readers without copying. Use only while the
       supplying API's owner is alive; this conversion does not retain storage. */
    inline std::string_view AsStringView(mc_string_view value) noexcept {
        return value.data ? std::string_view(value.data, value.length) : std::string_view{};
    }

    /* Exception for wrapper construction or rejected request submission. Catch
       this for synchronous failures; accepted requests report status in their
       callbacks. Copyable and movable, with an owned diagnostic message. */
    class Error : public std::runtime_error {
    public:
        explicit Error(mc_result result, std::string_view message = {})
            : std::runtime_error(message.empty()
                ? "musikcore error " + std::to_string(result) : std::string(message)),
              resultCode(result) {}

        Error(const Error& other) = default;
        Error &operator=(const Error& other) = default;
        Error(Error&& other) noexcept = default;
        Error &operator=(Error&& other) noexcept = default;

        mc_result Result() const noexcept { return resultCode; }

    private:
        mc_result resultCode;
    };

    /* owns engine services, request processing, and callback dispatch. select a
    fixed subset through mc_context_options::services, or MC_SERVICE_NONE for
    caller-owned libraries. keep a Context in the host event loop and call
    Dispatch after wakeups; it must outlive its users. neither copyable nor
    movable. dispatch, shutdown, and destruction use the dispatcher thread.
    destruction drains callbacks, so their state must still be alive. use
    `Close()` to handle a teardown error. failed final destruction aborts. */
    class Context {
    public:
        Context() : Context(nullptr) {}
        explicit Context(const mc_context_options &options) : Context(&options) {}
        ~Context() {
            const auto status = this->Close();
            if (status != MC_OK) {
                std::fprintf(stderr, "fatal contract violation at %s:%d: mc_context_destroy() returned %d\n",
                    __FILE__, __LINE__, static_cast<int>(status));
                std::abort();
            }
        }

        Context(const Context& other) = delete;
        Context &operator=(const Context& other) = delete;
        Context(Context&& other) = delete;
        Context &operator=(Context&& other) = delete;

        /* Wrapper-owned handle. Do not destroy it; valid until wrapper destruction. */
        mc_context *Get() noexcept { return context; }
        const mc_context *Get() const noexcept { return context; }
        mc_result Dispatch() { return mc_context_dispatch(context); }

        /** Queue work on the dispatcher. The context owns the callable until it returns. */
        template<typename Function> mc_result PostAsync(Function&& callback) {
            using Task = std::decay_t<Function>;
            auto* task = new Task(std::forward<Function>(callback));
            const auto result = mc_context_post_async(this->context, [](void* data) -> mc_result {
                std::unique_ptr<Task> owned(static_cast<Task*>(data));
                try {
                    (*owned)();
                    return MC_OK;
                }
                catch (...) {
                    return MC_ERROR_INTERNAL;
                }
            }, task);
            if (result != MC_OK) {
                delete task;
            }
            return result;
        }

        /** Run on the dispatcher and wait. A void callable returns MC_OK;
         * a callable returning mc_result passes its result back to the caller. */
        template<typename Function> mc_result PostSync(Function&& callback) {
            auto run = [&callback]() -> mc_result {
                if constexpr (std::is_void_v<std::invoke_result_t<Function&>>) {
                    callback();
                    return MC_OK;
                }
                else {
                    return callback();
                }
            };
            return mc_context_post_sync(this->context, [](void* data) -> mc_result {
                try {
                    return (*static_cast<decltype(run)*>(data))();
                }
                catch (...) {
                    return MC_ERROR_INTERNAL;
                }
            }, &run);
        }

        mc_result Cancel(mc_request_id request) { return mc_request_cancel(context, request); }
        mc_result Close() { return mc_context_destroy(&context); }
        mc_result Shutdown() { return mc_context_shutdown(context); }

        void SetLibrary(const Library& library);
        void ClearLibrary();
        std::optional<Library> GetLibrary() const;
        /* includes automatically selected prerequisites; fixed at creation. */
        mc_services Services() const {
            mc_services services = MC_SERVICE_NONE;
            const auto result = mc_context_get_services(this->context, &services);
            if (result != MC_OK) {
                throw Error(result);
            }
            return services;
        }

        mc_result SelectLibrary(mc_library_kind kind) { return mc_context_select_library(this->context, kind); }
        mc_result ReconnectRemoteLibrary() { return mc_context_reconnect_remote_library(this->context); }
        LibraryStatus GetLibraryStatus() const {
            LibraryStatus status;
            const auto result = mc_context_read_library_status(this->context,
                [](void* data, const mc_library_status* value) {
                    auto& status = *static_cast<LibraryStatus*>(data);
                    status.kind = value->kind;
                    status.state = value->state;
                    status.error = value->error;
                    status.configured = value->configured;
                    status.endpoint = std::string(AsStringView(value->endpoint));
                    status.serverVersion = std::string(AsStringView(value->server_version));
                }, &status);
            if (result != MC_OK) {
                throw Error(result);
            }
            return status;
        }
        mc_result SetLibraryChangedCallback(mc_library_changed_fn callback, void* data = nullptr) {
            return mc_context_set_library_changed_callback(this->context, callback, data);
        }

        /**
         * Select local playback or control the attached or configured server.
         *
         * @thread_any
         * @ingroup cpp_playback
         */
        mc_result ConfigurePlaybackDestination(mc_playback_destination destination) {
            return mc_context_configure_playback_destination(this->context, destination, nullptr);
        }

        /**
         * Control playback on a specific connected server while browsing any library.
         *
         * @thread_any
         * @ingroup cpp_playback
         */
        mc_result ConfigurePlaybackDestination(const Library& serverLibrary);

        /**
         * Open an owned handle for the selected destination. Throws Error if unavailable.
         *
         * @thread_any
         * @ingroup cpp_playback
         */
        Playback GetPlayback() const;

    private:
        explicit Context(const mc_context_options *options) {
            mc_error *error = nullptr;
            const auto result = mc_context_create(options, &context, &error);
            if (result != MC_OK) {
                /* Copy details before releasing the C error, including if construction throws. */
                struct OwnedError {
                    mc_error *value;
                    ~OwnedError() { mc_error_destroy(&value); }
                } owned{ error };
                throw Error(result, AsStringView(mc_error_get_message(owned.value)));
            }
        }

        mc_context *context = nullptr;
    };

} } }

#endif
