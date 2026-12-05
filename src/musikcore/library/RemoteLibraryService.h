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
#include <musikcore/db/Connection.h>

#include <musikcore/library/LibraryService.h>
#include <musikcore/library/IQuery.h>
#include <musikcore/net/WebSocketClient.h>

#include <list>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <unordered_map>
#include <string>
#include <stop_token>
#include <functional>

namespace musik { namespace core { namespace net {
    class RemotePlaybackService;
} } }

namespace musik { namespace core { namespace library {

    /* owns a remote connection and schedules typed queries on that connection. */
    class RemoteLibraryService :
        public LibraryService,
        public musik::core::runtime::IMessageTarget,
        public std::enable_shared_from_this<RemoteLibraryService>,
        public musik::core::net::WebSocketClient::Listener,
        public LibraryService::IResourceLocator
    {
        public:
            static constexpr int DefaultWebSocketPort = 7905;
            static constexpr int DefaultHttpPort = 7906;

            static constexpr uint64_t DefaultMaxPendingQueries = 64;

            using Client = musik::core::net::WebSocketClient;
            using Query = std::shared_ptr<musik::core::db::ISerializableQuery>;
            using MessageQueue = musik::core::runtime::IMessageQueue;

            struct ConnectionOptions {
                std::string host;
                std::string password;
                unsigned short websocketPort = DefaultWebSocketPort;
                unsigned short httpPort = DefaultHttpPort;
                bool websocketTls = false;
                bool httpTls = false;
                bool httpTlsAllowUntrustedCertificate = false;
                bool configured = true;
                int latencyTimeoutMs = Client::DefaultLatencyTimeoutMs;
                bool ignoreVersionMismatch = false;
                int transcoderBitrate = 0;
                std::string transcoderFormat;
            };

            using OptionsProvider = std::function<ConnectionOptions()>;

            RemoteLibraryService(std::string name, int id, MessageQueue* messageQueue,
                OptionsProvider options, bool reconnect, uint64_t maxPendingQueries = DefaultMaxPendingQueries);
            RemoteLibraryService(const RemoteLibraryService&) = delete;

            virtual ~RemoteLibraryService();

            /* LibraryService */
            bool Enqueue(QueryPtr query, Callback = Callback()) override;
            bool EnqueueAndWait(QueryPtr query, size_t timeoutMs = kWaitIndefinite, Callback = Callback()) override;
            musik::core::Indexer *Indexer() override;
            int Id() override;
            const std::string& Name() override;
            void SetMessageQueue(musik::core::runtime::IMessageQueue& queue) override;
            musik::core::runtime::IMessageQueue& GetMessageQueue() noexcept override { return *messageQueue; }
            LibraryService::IResourceLocator& GetResourceLocator() noexcept override { return *this; }
            bool IsConfigured() override;
            ConnectionState GetConnectionState() const override { return this->connectionState; }
            Type GetType() const noexcept override { return Type::Remote; }
            void Close() override;

            bool ReadThumbnail(int64_t id, std::vector<uint8_t>& bytes, size_t limit,
                std::stop_token canceled);

            /* IMessageTarget */
            void ProcessMessage(musik::core::runtime::IMessage &message) override;

            /* WebSocketClient::Listener */
            void OnClientInvalidPassword(Client* client) override;
            void OnClientStateChanged(Client* client, State newState, State oldState) override;
            void OnClientQuerySucceeded(Client* client, const std::string& messageId, Query query) override;
            void OnClientQueryFailed(Client* client, const std::string& messageId, Query query, Client::QueryError reason) override;

            /* IResourceLocator */
            std::string GetTrackUri(int64_t trackId, const std::string& originalUri) override;

            /* RemoteLibraryService */
            void Connect();
            void Disconnect();
            const musik::core::net::WebSocketClient& WebSocketClient() const;
            void ObservePlayback(const std::shared_ptr<net::RemotePlaybackService>& observer);
            Client& WebSocketClient() { return this->wsc; }
            enum class ConnectionQueryStatus { Accepted, Busy, Unavailable };
            ConnectionQueryStatus EnqueueForConnection(Query query, StateVersion connectionVersion, Callback callback);
            void DiscardConnectionQuery(const Query& query);

        private:
            class QueryCompletedMessage;

            struct QueryContext {
                std::shared_ptr<musik::core::db::ISerializableQuery> query;
                Callback callback;
                bool notify = true;
            };

            using QueryContextPtr = std::shared_ptr<QueryContext>;
            using QueryList = std::list<QueryContextPtr>;

            void RunQuery(QueryContextPtr context);
            void RunQueryOnLoopback(QueryContextPtr context);
            void RunQueryOnWebSocketClient(QueryContextPtr context);

            void OnQueryCompleted(const std::string& messageId, Query query);
            void OnQueryCompleted(QueryContextPtr context);
            void NotifyQueryCompleted(QueryContextPtr context);

            bool IsQueryInFlight(Query query);

            static constexpr int PlaybackCheckMessage = 5003;

            void SchedulePlaybackCheck();
            void OnClientMessage(const nlohmann::json& message) override;
            void NotifyPlayback(const nlohmann::json* message = nullptr);

            void ThreadProc();
            QueryContextPtr GetNextQuery();

            const OptionsProvider options;
            const bool reconnect;
            const uint64_t maxPendingQueries;
            QueryList queryQueue;

            musik::core::runtime::IMessageQueue* messageQueue;
            std::mutex playbackMutex;
            std::vector<std::weak_ptr<net::RemotePlaybackService>> playbackObservers;
            musik::core::net::WebSocketClient wsc;

            std::string identifier;
            int id;
            std::string name;

            std::unordered_map<std::string, QueryContextPtr> queriesInFlight;

            std::unique_ptr<std::thread> thread;
            std::condition_variable_any queueCondition, syncQueryCondition;
            std::recursive_mutex queueMutex;
            std::atomic<ConnectionState> connectionState{ ConnectionState::Disconnected };
            std::atomic<bool> exit;

    };

} } }
