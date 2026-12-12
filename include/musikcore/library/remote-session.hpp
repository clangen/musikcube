#ifndef MUSIKCORE_LIBRARY_REMOTE_SESSION_HPP
#define MUSIKCORE_LIBRARY_REMOTE_SESSION_HPP

#include <musikcore/library.hpp>

namespace musik { namespace core { namespace api {
    /** @addtogroup cpp_library
     * @{
     */

    /**
     * Owns one independently configured remote connection. Move-only. OpenLibrary returns the
     * same wrapper used for a local library.
     */
    class RemoteSession {
    public:
        using ConnectCompletion =
            std::function<void(mc_result status, mc_remote_state state, std::string_view diagnostic)>;

        explicit RemoteSession(const mc_remote_options& options) {
            mc_remote_session* handle = nullptr;
            const auto result = mc_remote_session_create(&options, &handle);
            if (result != MC_OK) {
                throw Error(result);
            }
            this->session.reset(handle);
        }

        RemoteSession(const RemoteSession& other) = delete;
        RemoteSession(RemoteSession&& other) noexcept = default;
        RemoteSession& operator=(const RemoteSession& other) = delete;
        RemoteSession& operator=(RemoteSession&& other) noexcept {
            if (this != &other) {
                this->session.reset();
                this->observer = std::move(other.observer);
                this->session = std::move(other.session);
            }
            return *this;
        }

        /**
         * Start a connection attempt. The context dispatcher reports its outcome to completion.
         * @thread_any
         */
        mc_request_id Connect(Context& context, ConnectCompletion completion) {
            return detail::submitRequest(std::move(completion), [&](void* state, mc_request_id* request) {
                return mc_remote_session_connect_async(
                    context.Get(), this->session.get(), CompleteConnect, state, request);
            });
        }

        /** Observers run only on context dispatch and may remove themselves. */
        mc_result SetCallback(Context& context, std::function<void(mc_remote_state state)> callback) {
            /* keep ownership changes on the callback thread. a callback can even replace itself. */
            return context.PostSync([&] {
                auto next = callback ? std::make_shared<Observer>(std::move(callback)) : nullptr;
                const auto status = mc_remote_session_set_callback(
                    context.Get(), this->session.get(), next ? Changed : nullptr, next.get());
                if (status == MC_OK) {
                    this->observer = std::move(next);
                }
                return status;
            });
        }

        mc_remote_state State() const noexcept { return mc_remote_session_state(this->session.get()); }
        /**
         * Disconnect the session. Existing library handles can no longer submit requests.
         * @thread_any
         */
        mc_result Disconnect() { return mc_remote_session_disconnect(this->session.get()); }

        /**
         * Open the connected remote library. Reopen it after reconnecting.
         * @thread_any
         */
        Library OpenLibrary() const {
            mc_library* library = nullptr;
            const auto result = mc_remote_session_open_library(this->session.get(), &library);
            if (result != MC_OK) {
                throw Error(result);
            }
            return Library(library);
        }

    private:
        /** Stateless. Copying and moving the deleter leave ownership with unique_ptr. */
        struct Deleter {
            void operator()(mc_remote_session* handle) const noexcept { mc_remote_session_destroy(&handle); }
        };

        struct Observer : std::enable_shared_from_this<Observer> {
            explicit Observer(std::function<void(mc_remote_state)> callback)
            : callback(std::move(callback)) {}

            const std::function<void(mc_remote_state)> callback;
        };

        static void MC_CALL CompleteConnect(
            mc_result status, mc_remote_state state, const mc_error* error, void* data) {
            const std::unique_ptr<ConnectCompletion> completion(static_cast<ConnectCompletion*>(data));
            (*completion)(status, state, AsStringView(mc_error_get_message(error)));
        }

        static void MC_CALL Changed(void* data, mc_remote_state state) {
            /* removal or session destruction inside the callback can release its
            storage; keep this invocation alive until user code returns. */
            const auto observer = static_cast<Observer*>(data)->shared_from_this();
            observer->callback(state);
        }

        std::shared_ptr<Observer> observer;
        std::unique_ptr<mc_remote_session, Deleter> session;
    };

    /** @} */
}}}

#endif
