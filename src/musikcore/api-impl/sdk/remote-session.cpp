#include <musikcore/library.h>

#include "../common/error.h"
#include "../common/primitives.h"

#include "context-internal.h"
#include "request.h"

#include <musikcore/library/RemoteLibraryService.h>
#include <musikcore/common/version.h>

#include <atomic>
#include <mutex>

namespace {
    using RemoteLibraryService = musik::core::library::RemoteLibraryService;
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

    /* a cancelled caller can read the last connection state while the socket still owns the message. */
    struct ConnectResult {
        std::atomic<mc_remote_state> state { MC_REMOTE_DISCONNECTED };
        std::string message;
    };
}

struct mc_remote_session {
    mc_remote_session(RemoteLibraryService::ConnectionOptions options, uint64_t maxPendingQueries)
    : library(std::make_shared<RemoteLibraryService>("Remote", nullptr, RemoteLibraryService::Scope::Shared,
        [options = std::move(options)] { return options; }, maxPendingQueries)) {
        this->stateChanged = this->library->ConnectionStateChanged.Subscribe([this](State state) { this->OnState(state); });
    }

    ~mc_remote_session() {
        this->stateChanged.Reset();
        for (const auto& weak : this->listeners) {
            if (auto listener = weak.lock()) {
                listener->Deactivate();
            }
        }
        this->Disconnect();
        this->library->Close();
    }

    void Disconnect() {
        this->Complete(MC_ERROR_CANCELLED, MC_REMOTE_DISCONNECTED);
        this->library->Disconnect();
    }

    void OnState(State state) {
        const auto reported = publicState(state, this->library->WebSocketClient().LastConnectionError());
        decltype(this->listeners) listeners;
        {
            std::lock_guard lock(this->mutex);
            this->observedState->store(reported);
            listeners = this->listeners;
        }
        for (const auto& weak : listeners) {
            if (auto listener = weak.lock()) {
                listener->Notify();
            }
        }
        const auto socket = this->library->WebSocketClient().ConnectionState();
        if (state == State::Connected && socket == RemoteLibraryService::Client::State::Connected) {
            this->Complete(MC_OK, MC_REMOTE_CONNECTED);
        }
        else if (state != State::Connecting && socket == RemoteLibraryService::Client::State::Disconnected) {
            const auto status = musik::core::ffi::exception_barrier(nullptr, [&]() -> mc_result {
                if (reported == MC_REMOTE_AUTHENTICATION_FAILED) {
                    this->Complete(MC_ERROR_IO, reported, "The server rejected the password.");
                }
                else if (reported == MC_REMOTE_INCOMPATIBLE_VERSION) {
                    const auto required = std::to_string(MUSIKCUBE_VERSION_MAJOR) + "." +
                        std::to_string(MUSIKCUBE_VERSION_MINOR) + ".x";
                    const auto version = this->library->WebSocketClient().LastServerVersion();
                    if (version.empty()) {
                        this->Complete(MC_ERROR_UNSUPPORTED, reported,
                            "Incompatible server. Authentication requires a valid server version and library UUID.");
                        return MC_OK;
                    }
                    this->Complete(MC_ERROR_UNSUPPORTED, reported,
                        "Incompatible server version '" + version + "'. This client requires musikcube server " +
                        required + ". Update the server or use a matching client.");
                }
                else {
                    this->Complete(MC_ERROR_IO, reported, "Could not connect. Check the server address and port.");
                }
                return MC_OK;
            });
            if (status != MC_OK) {
                this->Complete(status, reported);
            }
        }
    }

    void Complete(mc_result status, mc_remote_state state, std::string message = {}) {
        std::function<void(mc_result, mc_remote_state, std::string)> finish;
        std::function<void()> restore;
        {
            std::lock_guard<std::mutex> lock(this->mutex);
            finish = std::move(this->pending);
            if (state == MC_REMOTE_CONNECTED) {
                restore = this->restorePlayback;
            }
        }
        /* automatic retries have no pending connect callback. the queue
        still needs the authenticated source, even for a background session. */
        if (restore) {
            restore();
        }
        if (finish) {
            finish(status, state, std::move(message));
        }
    }

    const std::shared_ptr<RemoteLibraryService> library;
    std::mutex mutex;
    std::function<void(mc_result, mc_remote_state, std::string)> pending;
    std::function<void()> restorePlayback;
    const std::shared_ptr<std::atomic<mc_remote_state>> observedState =
        std::make_shared<std::atomic<mc_remote_state>>(MC_REMOTE_DISCONNECTED);
    std::vector<std::weak_ptr<musik::core::ffi::ContextNotification>> listeners;
    musik::core::api::Subscriptions<State>::Connection stateChanged;
};

using namespace musik::core::ffi;

mc_result MC_CALL mc_remote_session_create(const mc_remote_session_options *options, mc_remote_session **out_session) {
    if (!out_session || *out_session || !options || options->struct_size < offsetof(mc_remote_session_options, http_tls_allow_untrusted_certificate) ||
        !valid_text(options->host, false) || !valid_text(options->password))
    {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return exception_barrier(nullptr, [&]() -> mc_result {
        RemoteLibraryService::ConnectionOptions config;
        config.host = options->host;
        if (options->password) {
            config.password = options->password;
        }
        if (options->websocket_port) {
            config.websocketPort = options->websocket_port;
        }
        if (options->http_port) {
            config.httpPort = options->http_port;
        }
        config.websocketTls = options->websocket_tls;
        config.httpTls = options->http_tls;
        if (options->struct_size >= offsetof(mc_remote_session_options, http_tls_allow_untrusted_certificate) + sizeof(options->http_tls_allow_untrusted_certificate)) {
            config.httpTlsAllowUntrustedCertificate = options->http_tls_allow_untrusted_certificate != 0;
        }
        if (options->struct_size >= offsetof(mc_remote_session_options, transcode_mode) + sizeof(options->transcode_mode)) {
            const auto mode = options->transcode_mode;
            if (mode != MC_REMOTE_TRANSCODE_ORIGINAL && mode != MC_REMOTE_TRANSCODE_UNRECOGNIZED &&
                mode != MC_REMOTE_TRANSCODE_ALWAYS)
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            const auto format = options->struct_size >=
                    offsetof(mc_remote_session_options, transcoder_format) + sizeof(options->transcoder_format)
                ? options->transcoder_format
                : MC_REMOTE_TRANSCODER_MP3;
            const auto bitrate = options->struct_size >=
                    offsetof(mc_remote_session_options, transcoder_bitrate_kbps) + sizeof(options->transcoder_bitrate_kbps)
                ? options->transcoder_bitrate_kbps
                : 0;
            if (bitrate > RemoteLibraryService::MaxTranscoderBitrateKbps) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            switch (format) {
                case MC_REMOTE_TRANSCODER_MP3:
                    config.transcoderFormat = "mp3";
                    break;
                case MC_REMOTE_TRANSCODER_OPUS:
                    config.transcoderFormat = "opus";
                    break;
                case MC_REMOTE_TRANSCODER_OGG:
                    config.transcoderFormat = "ogg";
                    break;
                case MC_REMOTE_TRANSCODER_FLAC:
                    config.transcoderFormat = "flac";
                    break;
                case MC_REMOTE_TRANSCODER_AAC:
                    config.transcoderFormat = "aac";
                    break;
                default:
                    return MC_ERROR_INVALID_ARGUMENT;
            }
            if (mode != MC_REMOTE_TRANSCODE_ORIGINAL) {
                config.transcodeUnrecognizedOnly = mode == MC_REMOTE_TRANSCODE_UNRECOGNIZED;
                config.transcoderBitrate = bitrate ? static_cast<int>(bitrate) : 128;
            }
        }
        const auto maxPendingQueries = options->struct_size >=
            offsetof(mc_remote_session_options, max_pending_queries) + sizeof(options->max_pending_queries) &&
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
    mc_remote_connect_fn callback, void *user_data, mc_request_id *out_request)
{
    if (!out_request) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    *out_request = 0;
    if (!context || !session || !callback) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return exception_barrier(nullptr, [&]() -> mc_result {
        auto outcome = std::make_shared<ConnectResult>();
        std::unique_lock lock(session->mutex);
        if (session->pending) return MC_ERROR_BUSY;

        auto start = [&](auto finish, std::stop_token) -> mc_result {
            session->restorePlayback = {};
            if (context->services & MC_SERVICE_PLAYBACK) {
                /* the session can outlive its host. only the host dispatcher
                may touch the runtime or resolve a saved queue entry. */
                session->restorePlayback = [context, dispatcher = std::weak_ptr(context->mainDispatcher),
                    source = std::weak_ptr(session->library)] {
                    if (auto owner = dispatcher.lock()) {
                        owner->Notify([context, source] {
                            if (auto library = source.lock()) {
                                context->runtime->RestorePlaybackSource(CreateLibrary(library));
                            }
                        });
                    }
                };
            }
            session->pending = [outcome, finish = std::move(finish)](mc_result status, mc_remote_state connected,
                std::string message) {
                outcome->message = std::move(message);
                outcome->state = connected;
                finish(status);
            };
            lock.unlock();
            try {
                session->library->Connect();
                if (session->library->WebSocketClient().ConnectionState() == RemoteLibraryService::Client::State::Connected) {
                    session->Complete(MC_OK, MC_REMOTE_CONNECTED);
                }
            }
            catch (...) {
                session->Complete(MC_ERROR_INTERNAL, MC_REMOTE_DISCONNECTED);
            }
            return MC_OK;
        };

        auto completion = [outcome, callback, user_data](mc_result result) {
            /* cancellation can reach the caller while the socket is still filling the reply. */
            const char* message = result == MC_ERROR_CANCELLED ? nullptr : outcome->message.c_str();
            const CompletionError error(result, "Connect to server", message);
            callback(result, outcome->state.load(), error.Get(), user_data);
        };

        return context->mainDispatcher->Read(std::move(start), std::move(completion), out_request);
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

mc_result MC_CALL mc_remote_session_register_listener(mc_context* context, mc_remote_session* session,
    mc_remote_state_fn callback, void* data, mc_subscription** out)
{
    if (!context || !session || !callback || !out || *out) return MC_ERROR_INVALID_ARGUMENT;
    struct Subscription final : mc_subscription {
        std::shared_ptr<ContextNotification> listener;
        ~Subscription() override {
            if (listener) listener->Deactivate();
        }
    };

    return exception_barrier(nullptr, [&]() -> mc_result {
        auto subscription = std::make_unique<Subscription>();
        auto& listener = subscription->listener;
        const auto status = create_context_notification(context, [state = session->observedState, callback, data] {
            const mc_remote_session_event event {
                .struct_size = sizeof(mc_remote_session_event),
                .type = MC_REMOTE_SESSION_STATE_CHANGED,
                .payload = {
                    .state = state->load(),
                },
            };
            callback(data, &event);
        }, listener);
        if (status != MC_OK) return status;
        {
            std::lock_guard lock(session->mutex);
            std::erase_if(session->listeners, [](const auto& weak) { return weak.expired(); });
            session->listeners.emplace_back(listener);
            session->observedState->store(publicState(session->library->GetConnectionState(),
                session->library->WebSocketClient().LastConnectionError()));
        }
        listener->Notify();
        *out = subscription.release();
        return MC_OK;
    });
}
