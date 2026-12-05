#include <musikcore/api-impl/library/ConfiguredLibraries.h>
#include <musikcore/library/LibraryServices.h>
#include <musikcore/library.h>

#include "../common/error.h"
#include "../common/primitives.h"

#include "library-handles.h"
#include "request.h"

#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/common/version.h>
#include <musikcore/message-queue.hpp>

#include <atomic>
#include <mutex>
#include <thread>

namespace {
    using RemoteLibraryService = musik::core::library::RemoteLibraryService;
    using Queue = musik::core::runtime::MessageQueue;
    using State = RemoteLibraryService::ConnectionState;

    mc_remote_state publicState(State state,
        RemoteLibraryService::Client::ConnectionError error = RemoteLibraryService::Client::ConnectionError::None)
    {
        if (state == State::Disconnected && error == RemoteLibraryService::Client::ConnectionError::IncompatibleVersion) {
            return MC_REMOTE_INCOMPATIBLE_VERSION;
        }
        switch (state) {
            case State::Connected: return MC_REMOTE_CONNECTED;
            case State::Connecting: return MC_REMOTE_CONNECTING;
            case State::AuthenticationFailure: return MC_REMOTE_AUTHENTICATION_FAILED;
            case State::Disconnected: return MC_REMOTE_DISCONNECTED;
        }
        return MC_REMOTE_DISCONNECTED;
    }

    /* a queued completion owns its terminal details independently of later
    reconnects and session destruction. cancellation may race publication. */
    struct ConnectResult {
        std::mutex mutex;
        mc_result status = MC_ERROR_CANCELLED;
        mc_remote_state state = MC_REMOTE_DISCONNECTED;
        std::string message;
    };
}

struct mc_remote_session {
    mc_remote_session(RemoteLibraryService::ConnectionOptions options, uint64_t maxPendingQueries)
    : queue(std::make_shared<Queue>())
    , library(new RemoteLibraryService("Remote", 0, this->queue.get(),
        [options = std::move(options)] { return options; }, false, maxPendingQueries),
        [keepQueue = this->queue](RemoteLibraryService* remote) { delete remote; })
    {
        this->stateChanged = this->library->ConnectionStateChanged.Subscribe([this](State state) { this->OnState(state); });
        this->pump = std::thread([this] {
            while (this->queue->WaitForReady(this->stopping)) {
                this->queue->Dispatch();
            }
        });
    }

    ~mc_remote_session() {
        {
            std::lock_guard<std::mutex> lock(this->mutex);
            if (this->observer) {
                this->observer->Deactivate();
                this->observer.reset();
            }
        }
        this->Disconnect();
        this->stopping.store(true);
        this->queue->WakeWaiters();
        this->pump.join();
        this->stateChanged.Reset();
        this->library->Close();
    }

    void Disconnect() {
        this->Complete(MC_ERROR_CANCELLED, MC_REMOTE_DISCONNECTED);
        this->library->Disconnect();
    }

    void OnState(State state) {
        const auto reported = publicState(state, this->library->WebSocketClient().LastConnectionError());
        std::shared_ptr<musik::core::ffi::ContextNotification> observer;
        {
            std::lock_guard<std::mutex> lock(this->mutex);
            this->observedState->store(reported);
            observer = this->observer;
        }
        if (observer) {
            observer->Notify();
        }
        const auto socket = this->library->WebSocketClient().ConnectionState();
        if (state == State::Connected && socket == RemoteLibraryService::Client::State::Connected) {
            this->Complete(MC_OK, MC_REMOTE_CONNECTED);
        }
        else if (state != State::Connecting && socket == RemoteLibraryService::Client::State::Disconnected) {
            const auto status = musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
                if (reported == MC_REMOTE_INCOMPATIBLE_VERSION) {
                    const auto required = std::to_string(MUSIKCUBE_VERSION_MAJOR) + "." +
                        std::to_string(MUSIKCUBE_VERSION_MINOR) + ".x";
                    const auto version = this->library->WebSocketClient().LastServerVersion();
                    this->Complete(MC_ERROR_UNSUPPORTED, reported,
                        "Incompatible server version '" + version + "'. This client requires musikcube server " +
                        required + ". Update the server or use a matching client.");
                }
                else {
                    this->Complete(MC_ERROR_IO, reported);
                }
                return MC_OK;
            });
            if (status != MC_OK) {
                this->Complete(status, reported);
            }
        }
    }

    void Complete(mc_result status, mc_remote_state state, const std::string& message = {}) {
        std::function<void(mc_result, mc_remote_state, const std::string&)> finish;
        {
            std::lock_guard<std::mutex> lock(this->mutex);
            finish = std::move(this->pending);
        }
        if (finish) {
            finish(status, state, message);
        }
    }

    const std::shared_ptr<Queue> queue;
    const std::shared_ptr<RemoteLibraryService> library;
    std::mutex mutex;
    std::function<void(mc_result, mc_remote_state, const std::string&)> pending;
    const std::shared_ptr<std::atomic<mc_remote_state>> observedState =
        std::make_shared<std::atomic<mc_remote_state>>(MC_REMOTE_DISCONNECTED);
    std::shared_ptr<musik::core::ffi::ContextNotification> observer;
    std::atomic<bool> stopping { false };
    std::thread pump;
    musik::core::api::Subscriptions<State>::Connection stateChanged;
};

using namespace musik::core::ffi;

mc_result MC_CALL mc_remote_session_set_callback(mc_context* context, mc_remote_session* session,
    mc_remote_state_fn callback, void* userData)
{
    if (!context || !session) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        const auto state = session->observedState;
        std::shared_ptr<ContextNotification> next;
        const auto status = create_context_notification(context, [state, callback, userData] {
            if (callback) {
                callback(userData, state->load());
            }
        }, next);
        if (status != MC_OK) {
            return status;
        }
        {
            std::lock_guard<std::mutex> lock(session->mutex);
            if (session->observer) {
                session->observer->Deactivate();
            }
            if (!callback) {
                next->Deactivate();
                session->observer.reset();
                return MC_OK;
            }
            session->observedState->store(publicState(session->library->GetConnectionState(),
                session->library->WebSocketClient().LastConnectionError()));
            session->observer = next;
        }
        /* the snapshot is queued, never delivered inline during registration. */
        next->Notify();
        return MC_OK;
    });
}

mc_result MC_CALL mc_remote_session_create(const mc_remote_options *options, mc_remote_session **out_session) {
    if (!out_session || *out_session || !options || options->struct_size < offsetof(mc_remote_options, http_tls_allow_untrusted_certificate) ||
        !valid_text(options->host, false) || !valid_text(options->password))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return exception_barrier(nullptr, [&]() -> mc_result {
        RemoteLibraryService::ConnectionOptions config;
        config.host.assign(options->host.data, options->host.length);
        if (options->password.length) {
            config.password.assign(options->password.data, options->password.length);
        }
        if (options->websocket_port) {
            config.websocketPort = options->websocket_port;
        }
        if (options->http_port) {
            config.httpPort = options->http_port;
        }
        config.websocketTls = options->websocket_tls;
        config.httpTls = options->http_tls;
        if (options->struct_size >= offsetof(mc_remote_options, http_tls_allow_untrusted_certificate) + sizeof(options->http_tls_allow_untrusted_certificate)) {
            config.httpTlsAllowUntrustedCertificate = options->http_tls_allow_untrusted_certificate != 0;
        }
        const auto maxPendingQueries = options->struct_size >=
            offsetof(mc_remote_options, max_pending_queries) + sizeof(options->max_pending_queries) &&
            options->max_pending_queries
                ? options->max_pending_queries
                : RemoteLibraryService::DefaultMaxPendingQueries;
        *out_session = new mc_remote_session(std::move(config), maxPendingQueries);
        return MC_OK;
    });
}

void MC_CALL mc_remote_session_destroy(mc_remote_session **session) {
    if (session) {
        delete *session;
        *session = nullptr;
    }
}

mc_remote_state MC_CALL mc_remote_session_state(const mc_remote_session *session) {
    if (session) {
        return publicState(session->library->GetConnectionState(),
            session->library->WebSocketClient().LastConnectionError());
    }
    return MC_REMOTE_DISCONNECTED;
}

mc_result MC_CALL mc_remote_session_connect_async(mc_context *context, mc_remote_session *session,
    mc_remote_connect_fn completion, void *user_data, mc_request_id *out_request)
{
    if (!out_request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *out_request = 0;
    if (!context || !session || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return exception_barrier(nullptr, [&]() -> mc_result {
        auto outcome = std::make_shared<ConnectResult>();
        auto finish = std::make_shared<std::function<void(mc_result)>>();
        std::function<void(mc_result, mc_remote_state, const std::string&)> publish =
            [outcome, finish](mc_result status, mc_remote_state connected, const std::string& message) {
                const auto copied = exception_barrier(nullptr, [&]() -> mc_result {
                    std::lock_guard<std::mutex> lock(outcome->mutex);
                    outcome->message = message;
                    outcome->status = status;
                    outcome->state = connected;
                    return MC_OK;
                });
                (*finish)(copied == MC_OK ? status : copied);
            };
        {
            std::lock_guard<std::mutex> lock(session->mutex);
            if (session->pending) {
                return MC_ERROR_BUSY;
            }
            const auto status = reserve_external_request(context,
                [outcome, completion](mc_result result, void *data) {
                    /* do not hold the payload lock across user callbacks: they
                    may disconnect or release the session. cancellation's result
                    must not inherit another terminal outcome's error details. */
                    mc_remote_state state;
                    std::string message;
                    {
                        std::lock_guard<std::mutex> lock(outcome->mutex);
                        state = outcome->state;
                        if (result == outcome->status) {
                            message.swap(outcome->message);
                        }
                    }
                    const CompletionError error(result, "Connect to server", message.c_str());
                    completion(result, state, error.Get(), data);
                }, user_data, out_request, *finish);
            if (status != MC_OK) {
                return status;
            }
            session->pending = std::move(publish);
        }

        try {
            session->library->Connect();
            if (session->library->WebSocketClient().ConnectionVersion() != musik::core::StateVersion{}) {
                session->Complete(MC_OK, MC_REMOTE_CONNECTED);
            }
        }
        catch (...) {
            session->Complete(MC_ERROR_INTERNAL, MC_REMOTE_DISCONNECTED);
        }
        return MC_OK;
    });
}

mc_result MC_CALL mc_remote_session_disconnect(mc_remote_session *session) {
    if (!session) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return exception_barrier(nullptr, [&]() -> mc_result {
        session->Disconnect();
        return MC_OK;
    });
}

mc_result MC_CALL mc_remote_session_open_library(const mc_remote_session *session, mc_library **out_library) {
    if (!session || !out_library || *out_library) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return OpenLibraryHandle(session->library, out_library);
}

namespace musik { namespace core { namespace library { namespace backend {
    namespace {
        class ConfiguredRemote final : public OpenLibraryInstance {
        public:
            explicit ConfiguredRemote(std::string id) : id(std::move(id)) {}
            ~ConfiguredRemote() override { mc_remote_session_destroy(&this->session); }

            mc_result OpenView(Library::Shared& view) override {
                const auto service = this->session ? this->session->library : DefaultRemoteService();
                const auto generation = service->WebSocketClient().ConnectionVersion();
                view = generation == StateVersion {} ? nullptr : std::make_shared<Library>(service, generation, this->id);
                return view ? MC_OK : MC_ERROR_NOT_FOUND;
            }

            mc_remote_session* RemoteSession() override { return this->session; }
            mc_result Create(const mc_remote_options& options) {
                return mc_remote_session_create(&options, &this->session);
            }

        private:
            const std::string id;
            mc_remote_session* session = nullptr;
        };

        bool readPort(const nlohmann::json& values, const char* key, uint16_t& port) {
            const auto value = values.find(key);
            if (value == values.end()) {
                return true;
            }
            if (!value->is_number_unsigned() || value->get<uint64_t>() > UINT16_MAX) {
                return false;
            }
            port = value->get<uint16_t>();
            return true;
        }
    }

    mc_result RegisterRemoteFactory(ConfiguredLibraries& libraries) {
        return libraries.RegisterFactory(RemoteFactoryId, [](const LibraryConfiguration& configuration,
            std::unique_ptr<OpenLibraryInstance>& output) -> mc_result
        {
            auto instance = std::make_unique<ConfiguredRemote>(configuration.id);
            const auto settings = nlohmann::json::parse(configuration.settings, nullptr, false);
            if (!settings.is_object()) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (configuration.id != "remote" || !settings.empty()) {
                try {
                    const auto host = settings.at("host").get<std::string>();
                    const auto password = settings.value("password", std::string());
                    auto options = mc_remote_options MC_REMOTE_OPTIONS_DEFAULT;
                    options.host = { host.data(), host.size() };
                    options.password = { password.data(), password.size() };
                    options.websocket_tls = settings.value("websocket_tls", false);
                    options.http_tls = settings.value("http_tls", false);
                    options.http_tls_allow_untrusted_certificate = settings.value("http_tls_allow_untrusted_certificate", false);
                    if (!readPort(settings, "websocket_port", options.websocket_port) ||
                        !readPort(settings, "http_port", options.http_port))
                    {
                        return MC_ERROR_INVALID_ARGUMENT;
                    }
                    const auto limit = settings.find("max_pending_queries");
                    if (limit != settings.end()) {
                        if (!limit->is_number_unsigned()) {
                            return MC_ERROR_INVALID_ARGUMENT;
                        }
                        options.max_pending_queries = limit->get<uint64_t>();
                    }
                    const auto status = instance->Create(options);
                    if (status != MC_OK) {
                        return status;
                    }
                }
                catch (const nlohmann::json::exception&) {
                    return MC_ERROR_INVALID_ARGUMENT;
                }
            }
            output = std::move(instance);
            return MC_OK;
        });
    }
} } } }
