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

#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/config.h>
#include <musikcore/abi.h>
#include <functional>
#include <musikcore/net/RawWebSocketClient.h>
#include <musikcore/library/IQuery.h>
#include <musikcore/message.hpp>
#include <thread>
#include <condition_variable>
#include <nlohmann/json.hpp>
#include <vector>
#include <unordered_map>
#include <atomic>
#include <optional>
#include <memory>

namespace musik { namespace core { namespace net {

    class WebSocketClient {
    public:
        using ClientMessage = websocketpp::config::asio_client::message_type::ptr;
        using Connection = websocketpp::connection_hdl;

        using Query = std::shared_ptr<musik::core::db::ISerializableQuery>;

        enum class State : int {
            Disconnected = 0,
            Connecting = 1,
            Authenticating = 2,
            Connected = 3,
            Disconnecting = 4,
        };

        enum class QueryError : int {
            None = 0,
            QueryFailed = 1,
            Disconnected = 2,
            AuthFailed = 3,
            QueryNotFound = 4,
            ParseFailed = 5,
        };

        enum class ConnectionError : int {
            None = 0,
            InvalidPassword = 1,
            IncompatibleVersion = 2,
            ConnectionFailed = 3,
            ClosedByServer = 4,
        };

        class Listener {
        public:
            using Client = WebSocketClient;
            using State = Client::State;
            using QueryError = Client::QueryError;

            virtual void OnClientMessage(const nlohmann::json& message) {}
            /* Called on the socket thread after sending a keepalive ping. */
            virtual void OnClientKeepAliveTick() {}
            virtual void OnClientStateChanged(Client* client, State newState, State oldState) = 0;
        };

        WebSocketClient(Listener& listener, bool reconnect, size_t maxPendingQueries);

        WebSocketClient(const WebSocketClient&) = delete;
        virtual ~WebSocketClient();

        static constexpr int DefaultLatencyTimeoutMs = 5000;

        void Connect(const std::string& host, unsigned short port, const std::string& password, bool useTls,
            int latencyTimeoutMs = DefaultLatencyTimeoutMs, bool ignoreVersionMismatch = false);

        void Disconnect();

        State ConnectionState() const;
        ConnectionError LastConnectionError() const;
        std::string LastServerVersion() const;
        std::string Uri() const;

        struct ConnectionInfo {
            State state;
            StateVersion connectionVersion;
            StateVersion libraryVersion;
            int64_t apiVersion;
            bool playlistEvents;
            std::string libraryUuid;
        };

        ConnectionInfo GetConnectionInfo() const;

        /* queue a request on this connection attempt. buildOptions runs on the socket thread
        after the transport reserves room for the estimated frame size. */
        mc_result SendRequest(std::string name, std::string id, StateVersion connectionVersion, size_t bytes,
            std::function<nlohmann::json()> buildOptions);

        StateVersion ConnectionVersion(StateVersion libraryVersion = {}) const;
        using QueryCompletion = std::function<void(QueryError)>;
        mc_result EnqueueQuery(Query query, StateVersion connectionVersion, QueryCompletion completion);
        void DiscardQuery(const Query& query);

    private:
        void SetState(State state, ConnectionError error = ConnectionError::None);
        void SetDisconnected(ConnectionError errorCode);
        void StopSocket();
        void CreateSocket();
        void SchedulePing();
        mc_result QueueSend(size_t bytes, std::function<std::string()> frame);

        struct PendingQuery {
            Query query;
            QueryCompletion completion;
        };

        /* the wire ID identifies the reply, including for repeated reads of the same track. */
        std::unordered_map<std::string, PendingQuery> pendingQueries;
        const std::string deviceId;
        std::string authId;
        int64_t apiVersion = 0;
        bool playlistEvents = false;

        struct SocketContext {
            explicit SocketContext(StateVersion version)
            : version(version) {}

            /* each new socket gets a fresh version, including reconnects to the same server. */
            const StateVersion version;
            bool authenticated = false;
            size_t pendingBytes = 0;
            asio::io_context io;
            RawWebSocketClient client { io };
            asio::steady_timer timer { io };
        };

        std::unique_ptr<SocketContext> socket;
        Connection connection;
        std::jthread thread;
        std::condition_variable_any retry;
        std::mutex lifecycleMutex;
        mutable std::mutex mutex;
        bool useTls { false };
        int latencyTimeoutMs = DefaultLatencyTimeoutMs;
        bool ignoreVersionMismatch = false;
        std::string uri, password;
        ConnectionError connectionError { ConnectionError::None };
        std::string serverVersion;
        std::string libraryUuid;
        StateVersion libraryVersion;
        State state { State::Disconnected };
        Listener& listener;
        const bool reconnect;
        const size_t maxPendingQueries;
    };

}}}
