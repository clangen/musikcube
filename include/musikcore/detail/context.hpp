#ifndef MUSIKCORE_DETAIL_CONTEXT_HPP
#define MUSIKCORE_DETAIL_CONTEXT_HPP

#include <musikcore/context.h>
#include <musikcore/detail/string.hpp>
#include <musikcore/library/query.hpp>

#include <cstdio>
#include <functional>
#include <cstdlib>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <optional>
#include <string>
#include <string_view>

namespace musik { namespace core { namespace api {

    /** Owns a copy of the library status and its strings. @ingroup cpp_library */
    struct LibraryStatus {
        mc_library_kind kind = MC_LIBRARY_NONE;
        mc_library_connection_state state = MC_LIBRARY_DISCONNECTED;
        mc_library_connection_error error = MC_LIBRARY_CONNECTION_OK;
        bool configured = false;
        std::string endpoint;
        std::string serverVersion;
        mc_library_capabilities capabilities = 0;
        /** Persistent database UUID, empty when unavailable. Use Library::SameLibrary()
         * to check whether two live libraries can exchange IDs. */
        std::string uuid;
    };

    class Library;
    class Playback;
    /** @addtogroup cpp_context
     * @{
     */

    /** Adapt a C string view for C++ readers without copying. Use only while the
       supplying API's owner is alive; this conversion does not retain storage. */
    inline std::string_view AsStringView(mc_string_view value) noexcept {
        return value.data ? std::string_view(value.data, value.length) : std::string_view{};
    }

    /** Exception for wrapper construction or rejected request submission. Catch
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

        /**
         * Return the C API result code that caused the exception.
         * @thread_any
         */
        mc_result Result() const noexcept { return resultCode; }

    private:
        mc_result resultCode;
    };

    /** Owns one registration. Destruction disconnects it. Move-only. @ingroup cpp_events */
    class Listener {
    public:
        /** Create an empty listener. */
        Listener() = default;

        /** Take ownership of a C registration and keep its callback data alive until disconnection. */
        explicit Listener(mc_subscription* handle, std::shared_ptr<void> callback = {})
            : handle(handle, [callback = std::move(callback)](mc_subscription* value) {
                mc_unregister_listener(&value);
            }) {}

        Listener(const Listener&) = delete;
        Listener& operator=(const Listener&) = delete;

        /** Transfer this registration without interrupting notifications. */
        Listener(Listener&&) noexcept = default;

        /** Disconnect the previous listener and take ownership of the new registration. */
        Listener& operator=(Listener&&) noexcept = default;

        /** Disconnect this listener. Other listeners stay registered. @thread_any */
        void UnregisterListener() { this->handle.reset(); }

    private:
        std::shared_ptr<mc_subscription> handle;
    };

    namespace detail {
        template<class Handle, class Read>
        LibraryStatus readLibraryStatus(Handle handle, Read read) {
            LibraryStatus status;
            const auto result = read(handle, [](void* data, const mc_library_status* value) {
                auto& status = *static_cast<LibraryStatus*>(data);
                status.kind = value->kind;
                status.state = value->state;
                status.error = value->error;
                status.configured = value->configured;
                status.endpoint = value->endpoint;
                status.serverVersion = value->server_version;
                status.capabilities = value->capabilities;
                status.uuid = value->uuid;
            }, &status);
            if (result != MC_OK) {
                throw Error(result);
            }
            return status;
        }

        inline std::string checkedString(std::string_view value) {
            if (hasEmbeddedNull(value)) {
                throw Error(MC_ERROR_INVALID_ARGUMENT);
            }
            return std::string(value);
        }

        template<class Event>
        struct ListenerCallback : std::enable_shared_from_this<ListenerCallback<Event>> {
            explicit ListenerCallback(std::function<void(const Event&)> callback) : callback(std::move(callback)) {}

            static void MC_CALL Invoke(void* data, const Event* event) noexcept {
                /* a listener may unregister itself while its callback is running. */
                auto listener = static_cast<ListenerCallback*>(data)->shared_from_this();
                try {
                    listener->callback(*event);
                }
                catch (...) {
                    /* one listener must not prevent the others from receiving the event. */
                    std::fputs("musikcore: listener threw an exception\n", stderr);
                }
            }

            std::function<void(const Event&)> callback;
        };

        template<class Event, class Register>
        Listener registerListener(std::function<void(const Event&)> callback, Register registerCallback) {
            if (!callback) {
                throw Error(MC_ERROR_INVALID_ARGUMENT);
            }
            auto listener = std::make_shared<ListenerCallback<Event>>(std::move(callback));
            mc_subscription* handle = nullptr;
            const auto status = registerCallback(ListenerCallback<Event>::Invoke, listener.get(), &handle);
            if (status != MC_OK) {
                throw Error(status);
            }
            return Listener(handle, std::move(listener));
        }
    }

    /**
     * Owns the application’s services and runs their callbacks. Keep the context alive while
     * using those services. It cannot be copied or moved. Destroy it on the dispatcher thread,
     * outside callbacks. Destruction can run pending callbacks, so keep their data alive too.
     */
    class Context {
    public:
        /**
         * Create a context with all services enabled on this thread.
         * @thread_any
         */
        Context() : Context(nullptr) {}
        /**
         * Create a context with the requested services and wakeup hook.
         * @thread_any
         */
        explicit Context(const mc_context_options &options) : Context(&options) {}
        /**
         * Release the context. Destroy it outside callbacks on the dispatcher thread.
         * Call Close() to handle teardown errors. The destructor aborts if closing fails.
         * @thread_dispatcher
         */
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

        /**
         * Access the C handle. The wrapper owns it until Close() or destruction.
         * @thread_any
         */
        mc_context *Get() noexcept { return context; }
        /**
         * Access the C handle for read-only calls. The wrapper owns it until Close() or destruction.
         * @thread_any
         */
        const mc_context *Get() const noexcept { return context; }
        /**
         * Run ready callbacks on this thread. Call from the host event loop after a wakeup.
         * @thread_dispatcher
         */
        mc_result Dispatch() { return mc_context_dispatch(context); }

        /**
         * Wait for work and run one dispatch pass. No wakeup hook is needed.
         * Check your exit condition after each pass. See mc_context_wait_and_dispatch().
         * @thread_dispatcher
         */
        mc_result WaitAndDispatch() { return mc_context_wait_and_dispatch(this->context); }

        /**
         * Dispatch until this request's callback has returned. Other callbacks can also run.
         * MC_OK confirms delivery. The callback receives the operation result. See mc_request_wait().
         * @thread_dispatcher
         */
        mc_result Wait(mc_request_id request) { return mc_request_wait(this->context, request); }

        /** Queue work on the dispatcher. The context owns the callable until it returns.
         * @thread_any
         */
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
         * a callable returning mc_result passes its result back to the caller.
         * @thread_any
         */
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

        /**
         * Request cancellation. A write already sent may return MC_ERROR_IN_FLIGHT and still complete.
         * @thread_any
         */
        mc_result Cancel(mc_request_id request) { return mc_request_cancel(context, request); }
        /**
         * Shut down and release the handle. On error the context stays open.
         * @thread_dispatcher
         */
        mc_result Close() { return mc_context_destroy(&context); }
        /**
         * Stop services and finish callbacks. The context handle remains valid for Close().
         * @thread_dispatcher
         */
        mc_result Shutdown() { return mc_context_shutdown(context); }

        /**
         * Select a library for future requests.
         * @thread_any
         */
        void SetLibrary(const Library& library);
        /**
         * Clear the selected library on a context without managed services.
         * @thread_any
         */
        void ClearLibrary();
        /**
         * Get an owning handle to the selected library. An empty optional means no library is selected.
         * @thread_any
         */
        std::optional<Library> GetLibrary() const;

        /** Follow playlist changes on the selected library. Keep the listener alive. @thread_any */
        [[nodiscard]] Listener RegisterPlaylistListener(std::function<void(const mc_playlist_event&)> callback) {
            return detail::registerListener(std::move(callback), [&](auto invoke, void* data, mc_subscription** out) {
                return mc_playlist_register_listener(Get(), nullptr, invoke, data, out);
            });
        }

        /**
         * Search the names of values in one category, such as artist names.
         * @thread_any
         */
        mc_request_id FilterCategoriesByName(const CategoryNameQuery& query, CategoryPageCompletion completion);

        /**
         * List values in one category for tracks matching the supplied filter.
         * @thread_any
         */
        mc_request_id GetRelatedCategories(const RelatedCategoriesQuery& query, CategoryPageCompletion completion);

        /**
         * List the metadata fields available for category browsing.
         * @thread_any
         */
        mc_request_id ListCategoryFields(CategoryFieldsCompletion completion);

        /**
         * Fetch one page from the selected library. Switching libraries cancels a pending query.
         * @thread_any
         */
        mc_request_id QueryTracks(const TrackQuery& query, TrackQueryCompletion completion);

        /**
         * Open a track list whose membership and ordering stay fixed.
         * @thread_any
         */
        mc_request_id OpenTrackSearch(const TrackSearch& search, TrackSearchCompletion completion);

        /**
         * Open a saved playlist in playlist order, including duplicate tracks.
         * @thread_any
         */
        mc_request_id OpenPlaylist(int64_t id, TrackSearchCompletion completion);

        /**
         * Open the tracks belonging to the specified category value.
         * @thread_any
         */
        mc_request_id OpenCategory(
            std::string_view category, int64_t id, mc_track_search_order order, TrackSearchCompletion completion);

        /**
         * Return the ordered tracks below a library directory.
         * @thread_any
         */
        mc_request_id OpenDirectory(std::string_view directory, TrackSearchCompletion completion);

        /**
         * List saved playlists in the selected library.
         * @thread_any
         */
        mc_request_id ListPlaylists(PlaylistListCompletion completion);
        /**
         * Read the services selected at creation, including their required services.
         * @thread_any
         */
        mc_services Services() const {
            mc_services services = MC_SERVICE_NONE;
            const auto result = mc_context_get_services(this->context, &services);
            if (result != MC_OK) {
                throw Error(result);
            }
            return services;
        }

        /**
         * Select a library configured by the host.
         * @thread_any
         */
        mc_result SelectLibrary(mc_library_kind kind) { return mc_context_select_library(this->context, kind); }
        /**
         * Reconnect to the host’s configured remote library.
         * @thread_any
         */
        mc_result ReconnectRemoteLibrary() { return mc_context_reconnect_remote_library(this->context); }
        /**
         * Return a copy of the selected library’s status and connection details.
         * @thread_any
         */
        LibraryStatus GetLibraryStatus() const {
            return detail::readLibraryStatus(this->context, mc_context_read_library_status);
        }

        /** Register a listener on the context dispatcher. Keep the returned listener alive. @thread_any */
        [[nodiscard]] Listener RegisterLibraryListener(std::function<void(const mc_library_event&)> callback) {
            return detail::registerListener(std::move(callback), [&](auto invoke, void* data, mc_subscription** out) {
                return mc_library_register_listener(Get(), invoke, data, out);
            });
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

    /** @} */

} } }

#endif
