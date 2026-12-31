//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include <musikcore/library/LibraryUuid.h>
#include "pch.hpp"

#include <musikcore/net/WebSocketClient.h>
#include <musikcore/net/ServerWebSocketProtocol.h>
#include <musikcore/debug.h>
#include <musikcore/common/String.h>
#include <musikcore/message.hpp>
#include <musikcore/common/version.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#include <nlohmann/json.hpp>
#include <algorithm>
#include <random>
#include <utility>
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace wire = musik::core::net::server_websocket;

using namespace musik::core;
using namespace musik::core::sdk;
using namespace musik::core::net;
using namespace musik::core::runtime;

using ClientMessage = WebSocketClient::ClientMessage;
using Connection = WebSocketClient::Connection;

static constexpr int64_t kPingIntervalMs = 3500;
static constexpr size_t maxBufferedBytes = 4 * 1024 * 1024;

static std::atomic<int> nextMessageId(0);

static inline std::string generateMessageId() {
    return "integrated-websocket-client-" + std::to_string(nextMessageId.fetch_add(1));
}

static std::string generateDeviceId() {
    std::random_device random;
    return "musikcore-" + std::to_string(random()) + "-" + std::to_string(random()) + "-" + generateMessageId();
}

static std::string requestFrame(const char* name, const std::string& id, const std::string& deviceId,
    const nlohmann::json& options)
{
    return nlohmann::json {
        { wire::field::name, name },
        { wire::field::type, wire::type::request },
        { wire::field::id, id },
        { wire::field::device_id, deviceId },
        { wire::field::options, options },
    }.dump();
}

static inline bool isVersionCompatible(const std::string& str) {
    auto parts = str::Split(str, ".");
    return parts.size() == 3 && parts[0] == std::to_string(MUSIKCUBE_VERSION_MAJOR) &&
        parts[1] == std::to_string(MUSIKCUBE_VERSION_MINOR);
}

WebSocketClient::WebSocketClient(Listener& listener, bool reconnect, size_t maxPendingQueries)
: deviceId(generateDeviceId())
, listener(listener)
, reconnect(reconnect)
, maxPendingQueries(maxPendingQueries) {}

void WebSocketClient::CreateSocket() {
    auto version = this->socket ? this->socket->version : StateVersion{};
    version.Advance();
    this->socket = std::make_unique<SocketContext>(version);
    auto& client = this->socket->client;

    client.SetOpenHandler([this](Connection connection) {
        this->SetState(State::Authenticating);
        this->authId = generateMessageId();
        this->socket->client.Send(connection, requestFrame(wire::request::authenticate, this->authId, this->deviceId, { { wire::field::password, this->password } }));
    });

    client.SetFailHandler([this](Connection connection) {
        this->SetDisconnected(ConnectionError::ConnectionFailed);
    });

    client.SetMessageHandler([this](Connection connection, ClientMessage message) {
        const auto responseJson = nlohmann::json::parse(message->get_payload(), nullptr, false);
        if (!responseJson.is_object() || !responseJson.contains(wire::field::name) || !responseJson[wire::field::name].is_string() ||
            !responseJson.contains(wire::field::type) || !responseJson[wire::field::type].is_string() ||
            !responseJson.contains(wire::field::id) || !responseJson[wire::field::id].is_string()) {
            return;
        }

        this->listener.OnClientMessage(responseJson);

        auto name = responseJson[wire::field::name].get<std::string>();
        auto messageId = responseJson[wire::field::id].get<std::string>();
        if (name == wire::request::authenticate) {
            {
                std::unique_lock<decltype(this->mutex)> lock(this->mutex);
                if (this->state != State::Authenticating || responseJson[wire::field::type] != wire::type::response ||
                    messageId != this->authId) {
                    return;
                }
                const auto options = responseJson.find(wire::field::options);
                if (options != responseJson.end() && options->contains(wire::field::authenticated) &&
                    options->at(wire::field::authenticated) == false)
                {
                    lock.unlock();
                    this->SetDisconnected(ConnectionError::InvalidPassword);
                    return;
                }
                if (options == responseJson.end() || !options->contains(wire::field::authenticated) ||
                    options->at(wire::field::authenticated) != true || !options->contains(wire::field::environment) ||
                    !options->at(wire::field::environment).contains(wire::field::app_version) ||
                    !options->at(wire::field::environment).at(wire::field::app_version).is_string())
                {
                    lock.unlock();
                    this->SetDisconnected(ConnectionError::IncompatibleVersion);
                    return;
                }
                this->connection = connection;
                const auto& environment = options->at(wire::field::environment);
                const auto uuid = environment.find(wire::field::library_uuid);
                if (uuid == environment.end() || !uuid->is_string() ||
                    !musik::core::library::IsLibraryUuid(uuid->get_ref<const std::string&>()))
                {
                    lock.unlock();
                    this->SetDisconnected(ConnectionError::IncompatibleVersion);
                    return;
                }
                this->apiVersion = environment.contains(wire::field::api_version) &&
                    environment[wire::field::api_version].is_number_integer()
                    ? environment[wire::field::api_version].get<int64_t>()
                    : 0;
                this->playlistEvents = environment.contains(wire::field::playlist_events) &&
                    environment.at(wire::field::playlist_events) == true;
                this->serverVersion = environment[wire::field::app_version].get<std::string>();
                if (!this->ignoreVersionMismatch && !isVersionCompatible(this->serverVersion)) {
                    lock.unlock();
                    this->SetDisconnected(ConnectionError::IncompatibleVersion);
                    return;
                }

                /* only a successful login to a different database retires browsing views.
                a later return to the old UUID must not revive them. */
                if (this->libraryUuid != uuid->get_ref<const std::string&>()) {
                    this->libraryUuid = uuid->get<std::string>();
                    this->libraryVersion.Advance();
                }
            }
            this->SetState(State::Connected);
        }
        else if (name == wire::request::send_raw_query && responseJson[wire::field::type] == wire::type::response) {
            PendingQuery pending;
            {
                std::lock_guard lock(this->mutex);
                auto found = this->pendingQueries.find(messageId);
                if (found == this->pendingQueries.end()) {
                    return;
                }
                pending = std::move(found->second);
                this->pendingQueries.erase(found);
            }

            auto error = QueryError::None;
            try {
                const auto& options = responseJson.at(wire::field::options);
                if (options.value(wire::field::success, true)) {
                    pending.query->DeserializeResult(options.at(wire::field::raw_query_data).get<std::string>());
                }
                else {
                    error = QueryError::QueryFailed;
                }
            }
            catch (...) {
                error = QueryError::ParseFailed;
            }
            if (error != QueryError::None) {
                pending.query->Invalidate();
            }
            pending.completion(error);
        }
    });

    client.SetCloseHandler([this](auto code, const std::string& reason) {
        const bool rejected = this->ConnectionState() == State::Authenticating &&
            code == websocketpp::close::status::policy_violation && reason == wire::value::unauthenticated;
        this->SetDisconnected(rejected ? ConnectionError::InvalidPassword : ConnectionError::ClosedByServer);
    });
}

WebSocketClient::~WebSocketClient() {
    this->Disconnect();
}

WebSocketClient::ConnectionError WebSocketClient::LastConnectionError() const {
    std::unique_lock<decltype(this->mutex)> lock(this->mutex);
    return this->connectionError;
}

std::string WebSocketClient::LastServerVersion() const {
    std::unique_lock<decltype(this->mutex)> lock(this->mutex);
    return this->serverVersion;
}

WebSocketClient::State WebSocketClient::ConnectionState() const {
    std::unique_lock<decltype(this->mutex)> lock(this->mutex);
    return this->state;
}

std::string WebSocketClient::Uri() const {
    std::unique_lock<decltype(this->mutex)> lock(this->mutex);
    return this->uri;
}

void WebSocketClient::SetDisconnected(ConnectionError errorCode) {
    this->SetState(State::Disconnected, errorCode);
}

StateVersion WebSocketClient::ConnectionVersion(StateVersion libraryVersion) const {
    std::lock_guard lock(this->mutex);
    if (libraryVersion != StateVersion{} && libraryVersion != this->libraryVersion) {
        return {};
    }
    return this->state == State::Connected ? this->socket->version : StateVersion{};
}

mc_result WebSocketClient::EnqueueQuery(Query query, StateVersion version, QueryCompletion completion) {
    if (!query || !completion) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    auto id = generateMessageId();
    auto frame = requestFrame(wire::request::send_raw_query, id, this->deviceId,
        { { wire::field::raw_query_data, query->SerializeQuery() } });

    std::lock_guard lock(this->mutex);
    if (this->state != State::Connected || version != this->socket->version) {
        return MC_ERROR_IO;
    }
    if (this->pendingQueries.size() >= this->maxPendingQueries) {
        return MC_ERROR_BUSY;
    }
    const size_t bytes = frame.size();
    this->pendingQueries.emplace(id, PendingQuery { .query = std::move(query), .completion = std::move(completion) });
    mc_result status;
    try {
        status = this->QueueSend(bytes, [frame = std::move(frame)]() mutable { return std::move(frame); });
    }
    catch (...) {
        this->pendingQueries.erase(id);
        throw;
    }
    if (status != MC_OK) {
        this->pendingQueries.erase(id);
    }
    return status;
}

void WebSocketClient::DiscardQuery(const Query& query) {
    /* A posted send can still reach the server. Removing the pending query
       releases its callback and makes the socket ignore a later reply. */
    decltype(this->pendingQueries)::node_type removed;
    std::lock_guard lock(this->mutex);
    for (auto it = this->pendingQueries.begin(); it != this->pendingQueries.end(); ++it) {
        if (it->second.query == query) {
            removed = this->pendingQueries.extract(it);
            break;
        }
    }
}

void WebSocketClient::Connect(const std::string& host, unsigned short port, const std::string& password, bool useTls,
    int latencyTimeoutMs, bool ignoreVersionMismatch) {
    std::lock_guard lifecycle(this->lifecycleMutex);
    auto newUri = "ws://" + host + ":" + std::to_string(port);
    {
        std::lock_guard lock(this->mutex);
        /* a manual retry can coincide with an automatic one. let that
        attempt finish instead of disconnecting it under the new caller. */
        if (newUri == this->uri && password == this->password && useTls == this->useTls &&
            latencyTimeoutMs == this->latencyTimeoutMs && ignoreVersionMismatch == this->ignoreVersionMismatch &&
            (this->state == State::Connected || this->state == State::Connecting ||
                this->state == State::Authenticating))
        {
            return;
        }
    }

    this->StopSocket();
    std::lock_guard lock(this->mutex);
    this->useTls = useTls;
    this->latencyTimeoutMs = latencyTimeoutMs;
    this->ignoreVersionMismatch = ignoreVersionMismatch;
    this->uri = std::move(newUri);
    this->password = password;
    this->state = State::Connecting;
    this->thread = std::jthread([this](std::stop_token stop) {
        constexpr auto initialDelay = std::chrono::seconds(1);
        constexpr auto maximumDelay = std::chrono::seconds(30);
        auto delay = initialDelay;
        while (!stop.stop_requested()) {
            {
                std::lock_guard lock(this->mutex);
                if (stop.stop_requested()) {
                    break;
                }
                this->CreateSocket();
                this->serverVersion.clear();
                this->state = State::Connecting;
                this->connectionError = ConnectionError::None;
            }
            this->listener.OnClientStateChanged(this, State::Connecting, State::Disconnected);
            auto& client = this->socket->client;
            client.SetMode(this->useTls ? RawWebSocketClient::Mode::TLS : RawWebSocketClient::Mode::PlainText);
            client.SetPongTimeout(this->latencyTimeoutMs);
            client.Connect(this->uri);
            client.Run();
            this->SetState(State::Disconnected);

            std::unique_lock lock(this->mutex);
            if (!this->reconnect || this->connectionError == ConnectionError::InvalidPassword ||
                this->connectionError == ConnectionError::IncompatibleVersion)
            {
                break;
            }
            if (this->socket->authenticated) {
                delay = initialDelay;
            }
            this->retry.wait_for(lock, stop, delay, [] { return false; });
            delay = std::min(delay * 2, maximumDelay);
        }
        this->SetState(State::Disconnected);
    });
}

void WebSocketClient::Disconnect() {
    std::lock_guard lifecycle(this->lifecycleMutex);
    this->StopSocket();
}

/* Connect and Disconnect hold lifecycleMutex until the old thread has exited.
The socket thread can still take mutex to finish its requests and notifications. */
void WebSocketClient::StopSocket() {
    std::jthread thread;
    {
        std::lock_guard lock(this->mutex);
        thread = std::move(this->thread);
        if (thread.joinable()) {
            thread.request_stop();
            if (this->socket) {
                this->socket->io.stop();
            }
        }
    }
}

void WebSocketClient::SetState(State state, ConnectionError error) {
    decltype(this->pendingQueries) disconnected;
    State oldState;
    {
        std::unique_lock<decltype(this->mutex)> lock(this->mutex);
        /* a close frame following a protocol rejection must not overwrite its
        first terminal reason without publishing another state transition. */
        if (state == this->state) {
            return;
        }
        if (error != ConnectionError::None) {
            this->connectionError = error;
        }
        oldState = this->state;
        this->state = state;

        if (state == State::Disconnected) {
            this->connection.reset();
            disconnected.swap(this->pendingQueries);
            if (this->socket) {
                this->socket->timer.cancel();
            }
        }
        else if (state == State::Connected) {
            this->socket->authenticated = true;
            this->connectionError = ConnectionError::None;
            this->SchedulePing();
        }
    }

    for (auto& [id, pending] : disconnected) {
        pending.query->Invalidate();
        pending.completion(QueryError::Disconnected);
    }
    this->listener.OnClientStateChanged(this, state, oldState);
}

void WebSocketClient::SchedulePing() {
    this->socket->timer.expires_after(std::chrono::milliseconds(kPingIntervalMs));
    this->socket->timer.async_wait([this](const std::error_code& error) {
        if (!error && this->ConnectionState() == State::Connected) {
            this->socket->client.Send(this->connection, requestFrame(wire::request::ping, generateMessageId(),
                this->deviceId, nullptr));
            this->listener.OnClientKeepAliveTick();
            this->SchedulePing();
        }
    });
}

WebSocketClient::ConnectionInfo WebSocketClient::GetConnectionInfo() const {
    std::lock_guard lock(this->mutex);
    return {
        .state = this->state,
        .connectionVersion = this->socket ? this->socket->version : StateVersion{},
        .libraryVersion = this->libraryVersion,
        .apiVersion = this->apiVersion,
        .playlistEvents = this->playlistEvents,
        .libraryUuid = this->state == State::Connected ? this->libraryUuid : std::string{},
    };
}

mc_result WebSocketClient::SendRequest(std::string name, std::string id, StateVersion connectionVersion, size_t bytes,
    std::function<nlohmann::json()> buildOptions)
{
    std::lock_guard lock(this->mutex);
    if (this->state != State::Connected || connectionVersion != this->socket->version) {
        return MC_ERROR_IO;
    }
    auto frame = [this, name = std::move(name), id, buildOptions = std::move(buildOptions)] {
        return requestFrame(name.c_str(), id, this->deviceId, buildOptions());
    };
    return this->QueueSend(bytes, std::move(frame));
}

/* called with the socket lock held. account for frames waiting here and bytes
already buffered by websocketpp before accepting another send. */
mc_result WebSocketClient::QueueSend(size_t bytes, std::function<std::string()> frame) {
    auto& socket = *this->socket;
    if (socket.io.stopped()) {
        return MC_ERROR_IO;
    }
    if (bytes > maxBufferedBytes) {
        return MC_ERROR_REQUEST_TOO_LARGE;
    }
    if (socket.pendingBytes > maxBufferedBytes - bytes ||
        socket.client.BufferedBytes(this->connection) > maxBufferedBytes - bytes - socket.pendingBytes)
    {
        return MC_ERROR_QUEUE_FULL;
    }
    asio::post(socket.io, [this, &socket, bytes, frame = std::move(frame)] {
        try {
            const auto message = frame();
            std::lock_guard lock(this->mutex);
            socket.pendingBytes -= bytes;
            if (!socket.io.stopped() && this->state == State::Connected &&
                (message.size() > maxBufferedBytes || !socket.client.Send(this->connection, message)))
            {
                socket.io.stop();
            }
        }
        catch (...) {
            /* Disconnect so requests waiting for a reply receive an error. */
            socket.io.stop();
        }
    });
    socket.pendingBytes += bytes;
    return MC_OK;
}
