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

static const int64_t kPingIntervalMs = 3500;
static const int kPingMessage = 6000;

static const bool kDisableOfflineQueue = true;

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

WebSocketClient::WebSocketClient(IMessageQueue* messageQueue, Listener* listener)
: deviceId(generateDeviceId())
, listener(listener)
, messageQueue(nullptr) {
    this->SetMessageQueue(messageQueue);
}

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

        this->listener->OnClientMessage(responseJson);

        auto name = responseJson[wire::field::name].get<std::string>();
        auto messageId = responseJson[wire::field::id].get<std::string>();
        if (name == wire::request::authenticate) {
            {
                std::unique_lock<decltype(this->mutex)> lock(this->mutex);
                if (this->state != State::Authenticating || responseJson[wire::field::type] != wire::type::response ||
                    messageId != this->authId) {
                    return;
                }
                if (!responseJson.contains(wire::field::options) || !responseJson[wire::field::options].is_object() ||
                    !responseJson[wire::field::options].contains(wire::field::authenticated) || responseJson[wire::field::options][wire::field::authenticated] != true ||
                    !responseJson[wire::field::options].contains(wire::field::environment) || !responseJson[wire::field::options][wire::field::environment].is_object() ||
                    !responseJson[wire::field::options][wire::field::environment].contains(wire::field::app_version) ||
                    !responseJson[wire::field::options][wire::field::environment][wire::field::app_version].is_string()) {
                    lock.unlock();
                    this->SetDisconnected(ConnectionError::InvalidPassword);
                    return;
                }
                this->connection = connection;
                const auto& environment = responseJson[wire::field::options][wire::field::environment];
                this->apiVersion = environment.contains(wire::field::api_version) &&
                    environment[wire::field::api_version].is_number_integer()
                    ? environment[wire::field::api_version].get<int64_t>()
                    : 0;
                this->serverVersion = environment[wire::field::app_version].get<std::string>();
            }
            if (!this->ignoreVersionMismatch && !isVersionCompatible(this->serverVersion)) {
                this->SetDisconnected(ConnectionError::IncompatibleVersion);
            }
            else {
                this->SetState(State::Connected);
            }
        }
        else if (name == wire::request::send_raw_query && responseJson[wire::field::type] == wire::type::response) {
            Query query;
            {
                std::unique_lock<decltype(this->mutex)> lock(this->mutex);
                const auto pending = this->messageIdToQuery.find(messageId);
                if (pending == this->messageIdToQuery.end()) {
                    return;
                }

                /* claim the reply before deserializing or notifying the library. */
                query = std::move(pending->second);
                this->messageIdToQuery.erase(pending);
            }

            auto failure = QueryError::ParseFailed;
            try {
                const auto& options = responseJson.at(wire::field::options);
                if (options.value(wire::field::success, true)) {
                    query->DeserializeResult(options.at(wire::field::raw_query_data).get<std::string>());
                }
                else {
                    failure = QueryError::QueryFailed;
                }
            }
            catch (...) {
                this->listener->OnClientQueryFailed(this, messageId, query, failure);
                return;
            }

            if (failure == QueryError::QueryFailed) {
                this->listener->OnClientQueryFailed(this, messageId, query, failure);
            }
            else {
                this->listener->OnClientQuerySucceeded(this, messageId, query);
            }
        }
    });

    client.SetCloseHandler([this](Connection connection) {
        if (this->state == State::Authenticating) {
            this->SetDisconnected(ConnectionError::InvalidPassword);
            this->listener->OnClientInvalidPassword(this);
        }
        else {
            this->SetDisconnected(ConnectionError::ClosedByServer);
        }
    });
}

WebSocketClient::~WebSocketClient() {
    this->Disconnect();
    if (this->messageQueue) {
        this->messageQueue->Unregister(this);
    }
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

StateVersion WebSocketClient::ConnectionVersion() const {
    std::unique_lock<decltype(this->mutex)> lock(this->mutex);
    return this->state == State::Connected ? this->socket->version : StateVersion{};
}

std::string WebSocketClient::EnqueueQuery(Query query, StateVersion connectionVersion) {
    std::unique_lock<decltype(this->mutex)> lock(this->mutex);
    if (!query) {
        return "";
    }
    if (connectionVersion != StateVersion{} && (this->state != State::Connected || connectionVersion != this->socket->version)) {
        return "";
    }

    if (kDisableOfflineQueue && this->state != State::Connected) {
        query->Invalidate(); /* mark it as failed */
        return "";
    }
    auto messageId = generateMessageId();
    messageIdToQuery[messageId] = query;
    if (this->state == State::Connected) {
        this->socket->client.Send(this->connection, requestFrame(wire::request::send_raw_query, messageId, this->deviceId, { { wire::field::raw_query_data, query->SerializeQuery() } }));
    }
    return messageId;
}

void WebSocketClient::DiscardQuery(const std::string& messageId) {
    std::lock_guard lock(this->mutex);
    this->messageIdToQuery.erase(messageId);
}

void WebSocketClient::Connect(const std::string& host, unsigned short port, const std::string& password, bool useTls,
    int latencyTimeoutMs, bool ignoreVersionMismatch) {
    auto newUri = "ws://" + host + ":" + std::to_string(port);
    if (newUri != this->uri || password != this->password || useTls != this->useTls ||
        latencyTimeoutMs != this->latencyTimeoutMs || ignoreVersionMismatch != this->ignoreVersionMismatch ||
        this->state != State::Connected)
    {
        this->Disconnect();
        this->useTls = useTls;
        this->latencyTimeoutMs = latencyTimeoutMs;
        this->ignoreVersionMismatch = ignoreVersionMismatch;
        this->uri = newUri;
        this->password = password;
        if (this->uri.size()) {
            this->Reconnect();
        }
    }
}

void WebSocketClient::Reconnect() {
    this->Disconnect();

    std::unique_lock<decltype(this->mutex)> lock(this->mutex);
    this->serverVersion = "";

    // A stopped Asio loop still owns pending callbacks from its old socket.
    // Give each attempt a fresh loop so those callbacks cannot affect it.
    this->CreateSocket();

    const auto timeout = this->latencyTimeoutMs;
    this->connectionError = ConnectionError::None;

    /* callers can inspect the state as soon as `Reconnect()` returns. notify
    the listener from the worker after the new thread is installed. */
    const auto oldState = std::exchange(this->state, State::Connecting);
    this->thread = std::make_unique<std::thread>([this, timeout, oldState]() {
        std::string uri;

        {
            std::unique_lock<decltype(this->mutex)> lock(this->mutex);
            uri = this->uri;
        }

        this->listener->OnClientStateChanged(this, State::Connecting, oldState);
        if (uri.size()) {
            const auto mode = this->useTls ? RawWebSocketClient::Mode::TLS : RawWebSocketClient::Mode::PlainText;
            auto& client = this->socket->client;
            client.SetMode(mode);
            client.SetPongTimeout(timeout);
            client.Connect(uri);
            client.Run();
        }

        this->SetState(State::Disconnected);
    });
}

void WebSocketClient::Disconnect() {
    std::unique_ptr<std::thread> oldThread;

    {
        std::unique_lock<decltype(this->mutex)> lock(this->mutex);
        oldThread = std::unique_ptr<std::thread>(std::move(this->thread));
    }

    if (oldThread) {
        this->socket->io.stop();
        oldThread->join();
    }
}

void WebSocketClient::SendPendingQueries() {
    std::unique_lock<decltype(this->mutex)> lock(this->mutex);

    for (auto& kv : this->messageIdToQuery) {
        auto messageId = kv.first;
        auto query = kv.second;
        if (query) {
            this->socket->client.Send(this->connection, requestFrame(wire::request::send_raw_query, messageId, this->deviceId, { { wire::field::raw_query_data, query->SerializeQuery() } }));
        }
    }
}

void WebSocketClient::SetState(State state, ConnectionError error) {
    decltype(this->messageIdToQuery) disconnected;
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
            disconnected.swap(this->messageIdToQuery);
        }
        else if (state == State::Connected) {
            this->connectionError = ConnectionError::None;
            this->SendPendingQueries();
        }
    }

    /* The library queue can call into the client while submitting a query. */
    for (const auto& pending : disconnected) {
        this->listener->OnClientQueryFailed(this, pending.first, pending.second, QueryError::Disconnected);
    }
    this->listener->OnClientStateChanged(this, state, oldState);
}

void WebSocketClient::SetMessageQueue(IMessageQueue* messageQueue) {
    if (messageQueue == this->messageQueue) {
        return;
    }
    if (this->messageQueue) {
        this->messageQueue->Unregister(this);
    }
    this->messageQueue = messageQueue;
    if (this->messageQueue) {
        this->messageQueue->Register(this);
        this->messageQueue->Post(Message::Create(this, kPingMessage), kPingIntervalMs);
    }
}

/* IMessageTarget */
void WebSocketClient::ProcessMessage(IMessage& message) {
    if (message.Type() == kPingMessage) {
        std::unique_lock<decltype(this->mutex)> lock(this->mutex);
        if (this->state == State::Connected) {
            this->socket->client.Send(this->connection, requestFrame(wire::request::ping, generateMessageId(), this->deviceId, nullptr));
        }
        this->messageQueue->Post(Message::Create(this, kPingMessage), kPingIntervalMs);
    }
}

WebSocketClient::ConnectionInfo WebSocketClient::GetConnectionInfo() const {
    std::lock_guard lock(this->mutex);
    return {
        .state = this->state,
        .connectionVersion = this->socket ? this->socket->version : StateVersion{},
        .apiVersion = this->apiVersion,
    };
}

mc_result WebSocketClient::SendRequest(std::string name, std::string id, StateVersion connectionVersion, size_t bytes,
    std::function<nlohmann::json()> buildOptions)
{
    constexpr size_t maxBufferedBytes = 4 * 1024 * 1024;
    std::lock_guard lock(this->mutex);
    if (connectionVersion == StateVersion{} || this->state != State::Connected || this->socket->version != connectionVersion) {
        return MC_ERROR_IO;
    }
    if (bytes > maxBufferedBytes) {
        return MC_ERROR_REQUEST_TOO_LARGE;
    }
    if (this->socket->pendingBytes > maxBufferedBytes - bytes ||
        this->socket->client.BufferedBytes(this->connection) > maxBufferedBytes - bytes - this->socket->pendingBytes)
    {
        return MC_ERROR_QUEUE_FULL;
    }
    /* serialize on this socket's own loop. disconnect joins that loop before
    replacing it, so work admitted here can never reach a later connection. */
    asio::post(this->socket->io, [this, name = std::move(name), id = std::move(id),
        buildOptions = std::move(buildOptions), bytes, connectionVersion] {
        const auto frame = requestFrame(name.c_str(), id, this->deviceId, buildOptions());
        std::lock_guard guard(this->mutex);
        this->socket->pendingBytes -= bytes;
        if (this->state == State::Connected && this->socket->version == connectionVersion &&
            !this->socket->client.Send(this->connection, frame))
        {
            musik::debug::warning("websocket client", std::string("could not send ") + name);
        }
    });
    this->socket->pendingBytes += bytes;
    return MC_OK;
}
