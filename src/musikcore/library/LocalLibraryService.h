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

#include <musikcore/config.h>
#include <musikcore/db/Connection.h>

#include <musikcore/library/LibraryService.h>
#include <musikcore/library/IQuery.h>
#include <musikcore/library/QueryBase.h>

#include <list>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <optional>
#include <string>

namespace musik { namespace core { namespace library {

    struct LocalLibraryConfiguration {
        std::string directory;
        bool enableIndexer = false;
        /* omitted settings keep persisted roots and enable all available sources. */
        std::optional<std::vector<std::string>> scanUris;
        std::optional<std::vector<std::string>> enabledSourcePlugins;
    };

    /* owns a local catalog, its query worker and optional indexer. */
    class LocalLibraryService :
        public LibraryService,
        public musik::core::runtime::IMessageTarget,
        public std::enable_shared_from_this<LocalLibraryService>
    {
        public:
            using LocalQuery = musik::core::library::query::QueryBase;
            using LocalQueryPtr = std::shared_ptr<LocalQuery>;
            using MessageQueue = musik::core::runtime::IMessageQueue;

            static LibraryService::Shared Create(std::string name, int id, MessageQueue* messageQueue, bool enableIndexer = true);
            static std::shared_ptr<LocalLibraryService> CreateConfigured(std::string name, int id,
                MessageQueue& queue, const LocalLibraryConfiguration& configuration);

            LocalLibraryService(const LocalLibraryService&) = delete;
            virtual ~LocalLibraryService();

            /* LibraryService */
            bool Enqueue(QueryPtr query, Callback cb = Callback()) override;
            bool EnqueueAndWait(QueryPtr query, size_t timeoutMs = kWaitIndefinite, Callback cb = Callback()) override;
            musik::core::Indexer *Indexer() override;
            std::vector<std::pair<int32_t, std::string>> Sources() const override { return this->sources; }
            int Id() override;
            const std::string& Name() override;
            void SetMessageQueue(musik::core::runtime::IMessageQueue& queue) override;
            MessageQueue& GetMessageQueue() override { return *messageQueue; }
            IResourceLocator& GetResourceLocator() override;
            bool IsConfigured() override;

            /* call after provider bindings and catalog ownership are ready. */
            void ResumePendingMigrationScan();
            ConnectionState GetConnectionState() const override {
                return this->exit ? ConnectionState::Disconnected : ConnectionState::Connected;
            }
            Type GetType() const override { return Type::Local; }
            void Close() override;

            /* IMessageTarget */
            void ProcessMessage(musik::core::runtime::IMessage &message) override;

            /* implementation specific */
            db::Connection& GetConnection() { return this->db; }
            std::string GetLibraryDirectory();
            std::string GetDatabaseFilename();
            static void CreateDatabase(db::Connection &db);

            /* indexes */
            static bool CreateIndexes(db::Connection &db);
            static bool InvalidateTrackMetadata(db::Connection &db);

        private:
            class QueryCompletedMessage;

            struct QueryContext {
                LocalQueryPtr query;
                Callback callback;
            };

            using QueryContextPtr = std::shared_ptr<QueryContext>;
            using QueryList = std::list<QueryContextPtr>;

            LocalLibraryService(std::string name, int id, MessageQueue* messageQueue,
                const LocalLibraryConfiguration& configuration);

            void RunQuery(QueryContextPtr context, bool notify = true);
            void ThreadProc();
            QueryContextPtr GetNextQuery();

            QueryList queryQueue;

            musik::core::runtime::IMessageQueue* messageQueue;

            const std::string directory;
            int id;
            std::string name;

            std::thread* thread;
            std::condition_variable_any queueCondition;
            std::recursive_mutex mutex;
            std::atomic<bool> exit;

            std::vector<std::pair<int32_t, std::string>> sources;
            core::Indexer *indexer;
            core::db::Connection db;
    };

} } }
