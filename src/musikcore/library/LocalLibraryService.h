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

#include <musikcore/common/Contract.h>

#include <musikcore/config.h>
#include <musikcore/db/Connection.h>

#include <musikcore/library.h>
#include <musikcore/library/LibraryService.h>
#include <musikcore/library/IQuery.h>
#include <musikcore/library/QueryBase.h>

#include <musikcore/runtime/Dispatcher.h>
#include <atomic>
#include <filesystem>
#include <span>
#include <string>

namespace musik { namespace core {
    class Settings;
} }

namespace musik { namespace core { namespace library {

    namespace query {
        class SqliteTrackReader;
    }

    /* owns a local library, its query worker and optional indexer. */
    class LocalLibraryService : public LibraryService, public musik::core::runtime::IMessageTarget {
    public:
        using LocalQuery = musik::core::library::query::QueryBase;
        using LocalQueryPtr = std::shared_ptr<LocalQuery>;
        using MessageQueue = musik::core::runtime::IMessageQueue;
        using DispatcherPtr = std::shared_ptr<runtime::Dispatcher>;

        using Shared = std::shared_ptr<LocalLibraryService>;

        LocalLibraryService(const LocalLibraryService&) = delete;

        ~LocalLibraryService() override;

        static Shared Open(
            const char* directory, mc_library_access access, DispatcherPtr owner, bool enableIndexer,
            std::span<const Shared> writers);
        static std::filesystem::path DefaultDirectory(Settings& settings);
        static Shared OpenConfigured(DispatcherPtr owner, Scope scope, bool enableIndexer);

        /* LibraryService */
        bool Enqueue(QueryPtr query, Callback cb = Callback()) override;
        bool EnqueueAndWait(QueryPtr query, size_t timeoutMs = kWaitIndefinite, Callback cb = Callback()) override;
        musik::core::Indexer* Indexer() override;
        std::vector<std::pair<int32_t, std::string>> Sources() const override { return this->sources; }
        const std::string& Name() override;
        MessageQueue& GetMessageQueue() {
            return *this->messageQueue;
        }
        IResourceLocator& GetResourceLocator() override;
        bool IsConfigured() override { return this->hasPaths; }

        /* call after provider bindings and library ownership are ready. */
        void ResumePendingMigrationScan();
        ConnectionState GetConnectionState() const override { return ConnectionState::Connected; }
        Type GetType() const override { return Type::Local; }
        void Close() override;

        /* IMessageTarget */
        void ProcessMessage(musik::core::runtime::IMessage& message) override;

        /* implementation specific */
        const DispatcherPtr& Owner() const { return this->owner; }
        runtime::Dispatcher& Dispatcher() { return this->dispatcher; }
        db::Connection& GetConnection() { return this->db; }
        std::string GetLibraryDirectory();
        const std::string& GetDatabaseFilename() const { return this->filename; }
        mc_result OpenIndexerDatabase(db::Connection& connection, unsigned options = 0) const;
        bool ShouldRemoveMissingFiles() const;
        const std::shared_ptr<const query::SqliteTrackReader>& Reader() const { return this->reader; }
        const std::string& Uuid() const { return this->uuid; }
        static std::string CreateDatabase(db::Connection& db, std::span<const Shared> writers = {},
            mc_library_access access = MC_LIBRARY_READ_WRITE);

        /* indexes */
        static bool CreateIndexes(db::Connection& db);
        static bool InvalidateTrackMetadata(db::Connection& db);

    private:
        class QueryCompletedMessage;
        class Writer;

        LocalLibraryService(
            std::string name, std::string filename, DispatcherPtr owner, Scope scope, mc_library_access access);

        void Start(bool enableIndexer);
        bool OwnsDatabase(const std::filesystem::path& directory) const;

        runtime::Dispatcher dispatcher { "library" };

        const DispatcherPtr owner;
        std::unique_ptr<Writer> writer;
        std::string uuid;
        std::string filename;
        std::string name;

        std::vector<std::pair<int32_t, std::string>> sources;
        /* retained handles can read status while shutdown destroys the indexer. */
        std::atomic<bool> hasPaths { false };
        std::unique_ptr<core::Indexer> indexer;
        core::db::Connection db;
        std::shared_ptr<const query::SqliteTrackReader> reader;
    };

} } }
