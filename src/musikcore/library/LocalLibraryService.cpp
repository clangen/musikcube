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
#include <sqlite3.h>
#include "musikcore/common/Filesystem.h"

#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/config.h>
#include <musikcore/library/QueryBase.h>
#include <musikcore/library/query/ConfiguredPathsQuery.h>
#include <musikcore/library/query/MigrationScanQuery.h>
#include <musikcore/support/Common.h>
#include <musikcore/support/Settings.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/IndexerSourceId.h>
#include <musikcore/message.hpp>
#include <musikcore/debug.h>

#include <initializer_list>
#include <limits>
#include <filesystem>

static const std::string TAG = "LocalLibraryService";

namespace fs = std::filesystem;

using namespace musik::core;
using namespace musik::core::library;
using namespace musik::core::runtime;
using namespace std::chrono;

#define DATABASE_VERSION 14
#define VERBOSE_LOGGING 1
#define MESSAGE_QUERY_COMPLETED 5000

class LocalResourceLocator: public LibraryService::IResourceLocator {
    public:
        std::string GetTrackUri(
            int64_t trackId, const std::string& originalUri) override
        {
            return originalUri;
        }
} sResourceLocator;

class LocalLibraryService::QueryCompletedMessage: public Message {
    public:
        using QueryContextPtr = LocalLibraryService::QueryContextPtr;

        QueryCompletedMessage(IMessageTarget* target, QueryContextPtr context)
        : Message(target, MESSAGE_QUERY_COMPLETED, 0, 0) {
            this->context = context;
        }

        QueryContextPtr GetContext() noexcept {
            return this->context;
        }

    private:
        QueryContextPtr context;
};

LibraryService::Shared LocalLibraryService::Create(std::string name, int id, MessageQueue* messageQueue, bool enableIndexer) {
    LocalLibraryConfiguration configuration;
    configuration.enableIndexer = enableIndexer;
    return LibraryService::Shared(new LocalLibraryService(std::move(name), id, messageQueue, configuration));
}

std::shared_ptr<LocalLibraryService> LocalLibraryService::CreateConfigured(std::string name, int id,
    MessageQueue& queue, const LocalLibraryConfiguration& configuration)
{
    if (configuration.directory.empty()) {
        throw std::invalid_argument("configured SQLite library requires a directory");
    }
    return std::shared_ptr<LocalLibraryService>(new LocalLibraryService(std::move(name), id, &queue, configuration));
}

LocalLibraryService::LocalLibraryService(std::string name, int id, MessageQueue* messageQueue,
    const LocalLibraryConfiguration& configuration)
: messageQueue(messageQueue)
, directory(NormalizeDir(configuration.directory.empty() ? GetDataDirectory() + std::to_string(id) : configuration.directory))
, id(id)
, name(std::move(name))
, exit(false)
, indexer(nullptr) {
    fs::create_directories(sdk::fs::pathFromUtf8(this->directory));

    const auto filename = this->GetDatabaseFilename();
    if (this->db.Open(filename) != SQLITE_OK || sqlite3_db_readonly(this->db.NativeHandle(), "main") != 0) {
        throw fs::filesystem_error("Could not open writable library database", musik::core::sdk::fs::pathFromUtf8(filename),
            std::make_error_code(std::errc::io_error));
    }
    LocalLibraryService::CreateDatabase(this->db);

    /* querying an existing catalog must not start scanners or load providers. */
    std::unique_ptr<core::Indexer> indexer;
    if (configuration.enableIndexer) {
        indexer = std::make_unique<core::Indexer>(this->directory, filename, configuration);
        this->sources = indexer->GetSources();
    }

    /* register only once schema and optional indexer startup have succeeded. */
    if (this->messageQueue) {
        this->messageQueue->Register(this);
    }
    try {
        this->thread = new std::thread(std::bind(&LocalLibraryService::ThreadProc, this));
    }
    catch (...) {
        if (this->messageQueue) {
            this->messageQueue->Unregister(this);
        }
        throw;
    }
    this->indexer = indexer.release();
}

LocalLibraryService::~LocalLibraryService() {
    this->Close();
}

int LocalLibraryService::Id() {
    return this->id;
}

const std::string& LocalLibraryService::Name() {
    return this->name;
}

void LocalLibraryService::Close() {
    std::thread* thread = nullptr;

    {
        std::unique_lock<std::recursive_mutex> lock(this->mutex);

        delete this->indexer;
        this->indexer = nullptr;

        if (this->thread) {
            thread = this->thread;
            this->thread = nullptr;
            this->queryQueue.clear();
            this->exit = true;
        }
    }

    if (thread) {
        this->queueCondition.notify_all();
        thread->join();
        delete thread;
        if (this->messageQueue) {
            this->messageQueue->Unregister(this);
            this->messageQueue = nullptr;
        }
    }
}

void LocalLibraryService::ResumePendingMigrationScan() {
    if (!this->indexer) {
        return;
    }

    this->indexer->StartPendingSourceScans();

    auto pending = std::make_shared<query::MigrationScanQuery>();
    this->EnqueueAndWait(pending);
    if (pending->GetStatus() != db::IQuery::Finished) {
        throw std::system_error(std::make_error_code(std::errc::io_error), "Could not read pending migration scan");
    }
    if (pending->IsPending()) {
        this->indexer->Schedule(core::Indexer::SyncType::Local);
    }
}

bool LocalLibraryService::IsConfigured() {
    if (this->indexer) {
        std::vector<std::string> paths;
        this->indexer->GetPaths(paths);
        return !paths.empty();
    }

    /* saved scan roots still describe the catalog when no scanner is running. */
    auto query = std::make_shared<query::ConfiguredPathsQuery>();
    this->EnqueueAndWait(query);
    return query->GetResult();
}

std::string LocalLibraryService::GetLibraryDirectory() {
    return this->directory;
}

std::string LocalLibraryService::GetDatabaseFilename() {
    return this->GetLibraryDirectory() + "musik.db";
}

bool LocalLibraryService::Enqueue(QueryPtr query, Callback callback) {
    return this->EnqueueAndWait(query, 0LL, callback);
}

bool LocalLibraryService::EnqueueAndWait(QueryPtr query, size_t timeoutMs, Callback callback) {
    LocalQueryPtr localQuery = std::dynamic_pointer_cast<LocalQuery>(query);

    if (localQuery) {
        std::unique_lock<std::recursive_mutex> lock(this->mutex);

        if (this->exit) { /* closed */
            return false;
        }

        if (VERBOSE_LOGGING) {
            musik::debug::info(TAG, "query '" + localQuery->Name() + "' enqueued");
        }

        auto context = std::make_shared<QueryContext>();
        context->query = localQuery;
        context->callback = callback;

        if (timeoutMs == kWaitIndefinite) {
            this->RunQuery(context, !(localQuery->GetOptions() & LocalQuery::SuppressCompletionBroadcast));
        }
        else {
            queryQueue.push_back(context);
            queueCondition.notify_all();

            if (timeoutMs > 0) {
                while (!this->exit && (
                    context->query->GetStatus() == db::IQuery::Idle ||
                    context->query->GetStatus() == db::IQuery::Running)
                    )
                {
                    const auto result = this->queueCondition.wait_for(lock, timeoutMs * milliseconds(1));
                    if (result == std::cv_status::timeout) {
                        break;
                    }
                }
            }
        }

        return true;
    }

    return false;
}

LocalLibraryService::QueryContextPtr LocalLibraryService::GetNextQuery() {
    std::unique_lock<std::recursive_mutex> lock(this->mutex);
    while (!this->queryQueue.size() && !this->exit) {
        this->queueCondition.wait(lock);
    }

    if (this->exit) {
        return QueryContextPtr();
    }
    else {
        auto front = queryQueue.front();
        queryQueue.pop_front();
        return front;
    }
}

void LocalLibraryService::ThreadProc() {
    while (!this->exit) {
        auto query = GetNextQuery();
        if (query) {
            this->RunQuery(query, !(query->query->GetOptions() & LocalQuery::SuppressCompletionBroadcast));
            this->queueCondition.notify_all();
        }
    }
}

void LocalLibraryService::RunQuery(QueryContextPtr context, bool notify) {
    if (context) {
        auto query = context->query;

        if (VERBOSE_LOGGING) {
            musik::debug::info(TAG, "query '" + query->Name() + "' running");
        }

        query->Run(this->db);

        if (notify) {
            if (this->messageQueue) {
                this->messageQueue->Post(std::make_shared<QueryCompletedMessage>(this, context));
            }
            else {
                this->QueryCompleted.Publish(query.get());
            }
        }
        else if (context->callback) {
            context->callback(context->query);
        }

        if (VERBOSE_LOGGING) {
            musik::debug::info(TAG, u8fmt(
                "query '%s' finished with status=%d",
                query->Name().c_str(),
                query->GetStatus()));
        }
    }
}

void LocalLibraryService::SetMessageQueue(musik::core::runtime::IMessageQueue& queue) {
    if (this->messageQueue && this->messageQueue != &queue) {
        this->messageQueue->Unregister(this);
    }
    this->messageQueue = &queue;
    queue.Register(this);
}

LibraryService::IResourceLocator& LocalLibraryService::GetResourceLocator() {
    return sResourceLocator;
}

void LocalLibraryService::ProcessMessage(musik::core::runtime::IMessage &message) {
    if (message.Type() == MESSAGE_QUERY_COMPLETED) {
        auto context = dynamic_cast<QueryCompletedMessage*>(&message)->GetContext();
        auto query = context->query;

        this->QueryCompleted.Publish(context->query.get());

        if (context->callback) {
            context->callback(query);
        }
    }
}

musik::core::Indexer* LocalLibraryService::Indexer() {
    return this->indexer;
}

static void requireSchema(bool valid) {
    if (!valid) {
        throw fs::filesystem_error("Could not initialize library schema", std::make_error_code(std::errc::io_error));
    }
}

static void executeSchema(db::Connection& db, const char* sql) {
    requireSchema(db.Execute(sql) == db::Okay);
}

/* every migration requiring metadata repair records it in the same transaction. */
static void requireMigrationScan(db::Connection& db) {
    query::MigrationScanQuery pending(query::MigrationScanQuery::Operation::Require);
    requireSchema(pending.Run(db));
}

static bool hasColumn(db::Connection& db, const char* table, const char* column) {
    return sqlite3_table_column_metadata(db.NativeHandle(), "main", table, column,
        nullptr, nullptr, nullptr, nullptr, nullptr) == SQLITE_OK;
}

static void upgradeV1toV2(db::Connection &db) {
    /* ensure each track has an external_id */
    {
        int step;
        db::Statement update("UPDATE tracks SET external_id=? WHERE id=?", db);
        db::Statement query("SELECT id FROM tracks WHERE coalesce(external_id, '') == ''", db);
        while ((step = query.Step()) == db::Row) {
            const auto id = query.ColumnInt64(0);
            update.Reset();
            update.BindText(0, "local://" + std::to_string(id));
            update.BindInt64(1, id);
            requireSchema(update.Step() == db::Done);
        }
        requireSchema(step == db::Done);
    }

    /* update playlist_tracks.track_external_id */
    if (!hasColumn(db, "playlist_tracks", "track_id")) {
        return;
    }

    const char* externalIdUpdate =
        "UPDATE playlist_tracks "
        "SET track_external_id = coalesce(( "
        "  SELECT tracks.external_id"
        "  FROM tracks"
        "  WHERE playlist_tracks.track_id = tracks.id), track_external_id);";

    db::Statement update(externalIdUpdate, db);
    requireSchema(update.Step() == db::Done);
}

static void upgradeV2ToV3(db::Connection& db) {
    executeSchema(db, "DROP TABLE IF EXISTS albums");
    executeSchema(db, "DELETE from tracks");

    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS albums ("
        "id INTEGER PRIMARY KEY,"
        "name TEXT default '',"
        "thumbnail_id INTEGER default 0,"
        "sort_order INTEGER DEFAULT 0)");

    requireMigrationScan(db);
}

static void upgradeV3ToV4(db::Connection& db) {
    executeSchema(db, "UPDATE tracks SET filetime=0");
    requireMigrationScan(db);
}

static void upgradeV4ToV5(db::Connection& db) {
    executeSchema(db, "UPDATE tracks SET filetime=0");
    executeSchema(db, "UPDATE playlist_tracks SET sort_order=sort_order-1");
    requireMigrationScan(db);
}

static void upgradeV5ToV6(db::Connection& db) {
    executeSchema(db, "UPDATE tracks SET filetime=0");

    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS replay_gain ("
        "id INTEGER PRIMARY KEY,"
        "track_id INTEGER DEFAULT 0,"
        "album_gain REAL,"
        "album_peak REAL,"
        "track_gain REAL,"
        "track_peak REAL)");

    requireMigrationScan(db);
}

static void upgradeV6ToV7(db::Connection& db) {
    requireSchema(LocalLibraryService::InvalidateTrackMetadata(db));
    requireMigrationScan(db);
}

static void upgradeV7ToV8(db::Connection& db) {
    if (!hasColumn(db, "tracks", "directory_id")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN directory_id INTEGER");
    }
    requireSchema(LocalLibraryService::InvalidateTrackMetadata(db));
    requireMigrationScan(db);
}

static void upgradeV8ToV9(db::Connection& db) {
    if (!hasColumn(db, "tracks", "rating")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN rating INTEGER DEFAULT 0");
    }
    if (!hasColumn(db, "tracks", "last_played")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN last_played REAL DEFAULT null");
    }
    if (!hasColumn(db, "tracks", "play_count")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN play_count INTEGER DEFAULT 0");
    }
    if (!hasColumn(db, "tracks", "date_added")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN date_added REAL DEFAULT null");
    }
    if (!hasColumn(db, "tracks", "date_updated")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN date_updated REAL DEFAULT null");
    }
}

static void upgradeV9ToV10(db::Connection& db) {
    executeSchema(db, "UPDATE tracks set disc=1 where disc is null or disc like \"\"");
}

static void upgradeV10ToV11(db::Connection& db) {
    /* historical built-in virtual URIs identify their source without relying
    on the old compiler-dependent hash. keep playlist references in sync. */
    const auto migrate = [&](const char* plugin, const char* source, const char* prefix) {
        const auto id = library::IndexerSourceId(plugin, source);
        const std::string pattern = std::string(prefix) + "%";
        db::Statement tracks("UPDATE tracks SET source_id=? WHERE source_id<>0 AND external_id LIKE ?", db);
        tracks.BindInt32(0, id);
        tracks.BindText(1, pattern);
        requireSchema(tracks.Step() == db::Done);
        db::Statement playlists("UPDATE playlist_tracks SET source_id=? WHERE source_id<>0 AND track_external_id LIKE ?", db);
        playlists.BindInt32(0, id);
        playlists.BindText(1, pattern);
        requireSchema(playlists.Step() == db::Done);
    };
    migrate("org.musikcube.decoder.gme", "GME IDecoder", "gme://");
    migrate("org.musikcube.decoder.openmpt", "libopenmpt", "libopenmpt://");
    executeSchema(db, "DROP TABLE IF EXISTS indexer_source_ids");
}

static void setVersion(db::Connection& db, int version) {
    executeSchema(db, "DELETE FROM version");
    db::Statement stmt("INSERT INTO version VALUES(?)", db);
    stmt.BindInt32(0, version);
    requireSchema(stmt.Step() == db::Done);
}

static void createSchema(db::Connection& db) {
    const bool existing = hasColumn(db, "tracks", "id");

    /* the marker commits with destructive migrations and survives hosts that
    open catalogs without indexing services. schema creation itself needs no scan. */
    executeSchema(db, "CREATE TABLE IF NOT EXISTS pending_migration_scan (id INTEGER PRIMARY KEY CHECK(id=1))");

    /* tracks */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS tracks ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "track INTEGER DEFAULT 0,"
            "disc TEXT DEFAULT '1',"
            "bpm REAL DEFAULT 0,"
            "duration INTEGER DEFAULT 0,"
            "filesize INTEGER DEFAULT 0,"
            "visual_genre_id INTEGER DEFAULT 0,"
            "visual_artist_id INTEGER DEFAULT 0,"
            "album_artist_id INTEGER DEFAULT 0,"
            "path_id INTEGER,"
            "directory_id INTEGER,"
            "album_id INTEGER DEFAULT 0,"
            "title TEXT DEFAULT '',"
            "filename TEXT DEFAULT '',"
            "filetime INTEGER DEFAULT 0,"
            "thumbnail_id INTEGER DEFAULT 0,"
            "source_id INTEGER DEFAULT 0,"
            "visible INTEGER DEFAULT 1,"
            "external_id TEXT DEFAULT null,"
            "rating INTEGER DEFAULT 0,"
            "last_played REAL DEFAULT null,"
            "play_count INTEGER DEFAULT 0,"
            "date_added REAL DEFAULT null,"
            "date_updated REAL DEFAULT null)");

    /* genres tables */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS genres ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "name TEXT default '',"
            "aggregated INTEGER DEFAULT 0,"
            "sort_order INTEGER DEFAULT 0)");

    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS track_genres ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "track_id INTEGER DEFAULT 0,"
            "genre_id INTEGER DEFAULT 0)");

    /* artist tables */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS artists ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "name TEXT default '',"
            "aggregated INTEGER DEFAULT 0,"
            "sort_order INTEGER DEFAULT 0)");

    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS track_artists ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "track_id INTEGER DEFAULT 0,"
            "artist_id INTEGER DEFAULT 0)");

    /* arbitrary metadata */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS meta_keys ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "name TEXT)");

    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS meta_values ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "meta_key_id INTEGER DEFAULT 0,"
            "sort_order INTEGER DEFAULT 0,"
            "content TEXT)");

    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS track_meta ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "track_id INTEGER DEFAULT 0,"
            "meta_value_id INTEGER DEFAULT 0)");

    /* albums */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS albums ("
            "id INTEGER PRIMARY KEY,"
            "name TEXT default '',"
            "thumbnail_id INTEGER default 0,"
            "sort_order INTEGER DEFAULT 0)");

    /* indexer paths */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS paths ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "path TEXT default '')");

    /* browse directories */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS directories ("
        "id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "name TEXT NOT NULL)");

    /* thumbnails */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS thumbnails ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "filename TEXT DEFAULT '',"
            "filesize INTEGER DEFAULT 0,"
            "checksum INTEGER DEFAULT 0"
            ")");

    /* playlists */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS playlists ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "name TEXT default '',"
            "user_id INTEGER default 0"
            ")");

    /* playlist tracks */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS playlist_tracks ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "playlist_id INTEGER DEFAULT 0,"
            "track_external_id TEXT NOT NULL DEFAULT '',"
            "source_id INTEGER DEFAULT 0,"
            "sort_order INTEGER DEFAULT 0"
            ")");

    /* null ownership preserves existing global playlists; source zero owns
    file playlists. enforce membership even for writes outside the consumer API. */
    if (!hasColumn(db, "playlists", "source_id")) {
        executeSchema(db, "ALTER TABLE playlists ADD COLUMN source_id INTEGER DEFAULT NULL CHECK(source_id>=0)");
    }
    executeSchema(db,
        "CREATE TRIGGER IF NOT EXISTS playlist_source_insert BEFORE INSERT ON playlist_tracks "
        "WHEN EXISTS (SELECT 1 FROM playlists p WHERE p.id=NEW.playlist_id "
        "AND p.source_id IS NOT NULL AND NEW.source_id IS NOT p.source_id) "
        "BEGIN SELECT RAISE(ABORT,'playlist track source does not match owner'); END");
    executeSchema(db,
        "CREATE TRIGGER IF NOT EXISTS playlist_source_update BEFORE UPDATE OF playlist_id,source_id ON playlist_tracks "
        "WHEN EXISTS (SELECT 1 FROM playlists p WHERE p.id=NEW.playlist_id "
        "AND p.source_id IS NOT NULL AND NEW.source_id IS NOT p.source_id) "
        "BEGIN SELECT RAISE(ABORT,'playlist track source does not match owner'); END");
    executeSchema(db,
        "CREATE TRIGGER IF NOT EXISTS playlist_owner_update BEFORE UPDATE OF source_id,id ON playlists "
        "WHEN NEW.source_id IS NOT NULL AND EXISTS (SELECT 1 FROM playlist_tracks t "
        "WHERE t.playlist_id=NEW.id AND t.source_id IS NOT NEW.source_id) "
        "BEGIN SELECT RAISE(ABORT,'playlist owner does not match existing tracks'); END");
    executeSchema(db,
        "CREATE TRIGGER IF NOT EXISTS playlist_owner_insert BEFORE INSERT ON playlists "
        "WHEN NEW.source_id IS NOT NULL AND EXISTS (SELECT 1 FROM playlist_tracks t "
        "WHERE t.playlist_id=NEW.id AND t.source_id IS NOT NEW.source_id) "
        "BEGIN SELECT RAISE(ABORT,'playlist owner does not match existing tracks'); END");

    /* replay gain */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS replay_gain ("
        "id INTEGER PRIMARY KEY,"
        "track_id INTEGER DEFAULT 0,"
        "album_gain REAL,"
        "album_peak REAL,"
        "track_gain REAL,"
        "track_peak REAL)");

    /* version */
    executeSchema(db, "CREATE TABLE IF NOT EXISTS version (version INTEGER default 1)");

    int lastVersion = existing ? 1 : DATABASE_VERSION;
    {
        db::Statement statement("SELECT version FROM version", db);
        const auto step = statement.Step();
        requireSchema(step == db::Row || step == db::Done);
        if (step == db::Row) {
            lastVersion = statement.ColumnInt32(0);
        }
    }

    /* older catalogs can already contain some migration columns. */
    if (!hasColumn(db, "tracks", "source_id")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN source_id INTEGER DEFAULT 0");
        executeSchema(db, "UPDATE tracks SET source_id=0 WHERE source_id is null");
    }
    if (!hasColumn(db, "tracks", "visible")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN visible INTEGER DEFAULT 1");
        executeSchema(db, "UPDATE tracks SET visible=1 WHERE visible is null");
    }
    if (!hasColumn(db, "tracks", "external_id")) {
        executeSchema(db, "ALTER TABLE tracks ADD COLUMN external_id TEXT DEFAULT null");
    }

    /* create our simplified, de-normalized track table view */
    executeSchema(db, "DROP VIEW IF EXISTS tracks_view");

    executeSchema(db,
        "CREATE VIEW tracks_view AS "
        "SELECT DISTINCT "
            " t.id, t.track, t.disc, t.bpm, t.duration, t.filesize, t.title, t.filename, "
            " t.thumbnail_id, t.external_id, t.rating, t.last_played, t.play_count, t.date_added, "
            " t.date_updated, al.name AS album, alar.name AS album_artist, gn.name AS genre, "
            " ar.name AS artist, t.filetime, t.visual_genre_id, t.visual_artist_id, t.album_artist_id, "
            " t.album_id "
        "FROM "
            " tracks t, albums al, artists alar, artists ar, genres gn "
        "WHERE "
            " t.album_id=al.id AND t.album_artist_id=alar.id AND "
            " t.visual_genre_id=gn.id AND t.visual_artist_id=ar.id ");

    /* ensure the 'track_external_id' column exists, then create the indexes */
    if (!hasColumn(db, "playlist_tracks", "track_external_id")) {
        executeSchema(db, "ALTER TABLE playlist_tracks ADD COLUMN track_external_id TEXT NOT NULL DEFAULT ''");
    }
    if (!hasColumn(db, "playlist_tracks", "source_id")) {
        executeSchema(db, "ALTER TABLE playlist_tracks ADD COLUMN source_id INTEGER DEFAULT 0");
    }

    /* rebuild the extended metadata track view. */
    executeSchema(db, "DROP VIEW IF EXISTS extended_metadata");
    executeSchema(db,
        "CREATE VIEW extended_metadata AS "
        "SELECT DISTINCT "
            "tracks.id, tracks.external_id, tracks.source_id, meta_keys.id AS meta_key_id, track_meta.meta_value_id, "
            "meta_keys.name AS key, meta_values.content AS value "
        "FROM "
            "track_meta, meta_values, meta_keys, tracks "
        "WHERE "
            "tracks.id == track_meta.track_id AND "
            "meta_values.id = track_meta.meta_value_id AND "
            "meta_values.meta_key_id == meta_keys.id ");

    /* session play queue table */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS last_session_play_queue ( "
            "id INTEGER PRIMARY KEY AUTOINCREMENT, "
            "track_id INTEGER)");

    /* upgrade playlist tracks table */
    if (lastVersion == 1) {
        upgradeV1toV2(db);
    }

    if (lastVersion >= 1 && lastVersion < 3) {
        upgradeV2ToV3(db);
    }

    if (lastVersion >= 1 && lastVersion < 4) {
        upgradeV3ToV4(db);
    }

    if (lastVersion >= 1 && lastVersion < 5) {
        upgradeV4ToV5(db);
    }

    if (lastVersion >= 1 && lastVersion < 6) {
        upgradeV5ToV6(db);
    }

    if (lastVersion >= 1 && lastVersion < 7) {
        upgradeV6ToV7(db);
    }

    if (lastVersion >= 1 && lastVersion < 8) {
        upgradeV7ToV8(db);
    }

    if (lastVersion >= 1 && lastVersion < 9) {
        upgradeV8ToV9(db);
    }

    if (lastVersion >= 1 && lastVersion < 10) {
        upgradeV9ToV10(db);
    }

    if (lastVersion >= 1 && lastVersion < 11) {
        upgradeV10ToV11(db);
    }

    /* Preserve existing row identities while giving every playlist occurrence a durable ID.
       Schema creation runs in a transaction, including the table and trigger replacement. */
    if (!hasColumn(db, "playlist_tracks", "id")) {
        executeSchema(db,
            "CREATE TABLE playlist_tracks_with_ids ("
            "id INTEGER PRIMARY KEY AUTOINCREMENT,"
            "playlist_id INTEGER DEFAULT 0,"
            "track_external_id TEXT NOT NULL DEFAULT '',"
            "source_id INTEGER DEFAULT 0,"
            "sort_order INTEGER DEFAULT 0)");
        executeSchema(db,
            "INSERT INTO playlist_tracks_with_ids (id,playlist_id,track_external_id,source_id,sort_order) "
            "SELECT rowid,playlist_id,track_external_id,source_id,sort_order FROM playlist_tracks");
        executeSchema(db, "DROP TRIGGER playlist_owner_update");
        executeSchema(db, "DROP TRIGGER playlist_owner_insert");
        executeSchema(db, "DROP TABLE playlist_tracks");
        executeSchema(db, "ALTER TABLE playlist_tracks_with_ids RENAME TO playlist_tracks");
        executeSchema(db,
            "CREATE TRIGGER playlist_owner_update BEFORE UPDATE OF source_id,id ON playlists "
            "WHEN NEW.source_id IS NOT NULL AND EXISTS (SELECT 1 FROM playlist_tracks t "
            "WHERE t.playlist_id=NEW.id AND t.source_id IS NOT NEW.source_id) "
            "BEGIN SELECT RAISE(ABORT,'playlist owner does not match existing tracks'); END");
        executeSchema(db,
            "CREATE TRIGGER playlist_owner_insert BEFORE INSERT ON playlists "
            "WHEN NEW.source_id IS NOT NULL AND EXISTS (SELECT 1 FROM playlist_tracks t "
            "WHERE t.playlist_id=NEW.id AND t.source_id IS NOT NEW.source_id) "
            "BEGIN SELECT RAISE(ABORT,'playlist owner does not match existing tracks'); END");
        executeSchema(db,
            "CREATE TRIGGER playlist_source_insert BEFORE INSERT ON playlist_tracks "
            "WHEN EXISTS (SELECT 1 FROM playlists p WHERE p.id=NEW.playlist_id "
            "AND p.source_id IS NOT NULL AND NEW.source_id IS NOT p.source_id) "
            "BEGIN SELECT RAISE(ABORT,'playlist track source does not match owner'); END");
        executeSchema(db,
            "CREATE TRIGGER playlist_source_update BEFORE UPDATE OF playlist_id,source_id ON playlist_tracks "
            "WHEN EXISTS (SELECT 1 FROM playlists p WHERE p.id=NEW.playlist_id "
            "AND p.source_id IS NOT NULL AND NEW.source_id IS NOT p.source_id) "
            "BEGIN SELECT RAISE(ABORT,'playlist track source does not match owner'); END");
    }

    /* older writers used 1.0 for a missing tag. those rows cannot recover whether a real
    unity value was supplied. rebuilding also removes the old column defaults. */
    if (lastVersion < 14) {
        executeSchema(db, "CREATE TABLE replay_gain_nullable (id INTEGER PRIMARY KEY, track_id INTEGER DEFAULT 0, "
            "album_gain REAL, album_peak REAL, track_gain REAL, track_peak REAL)");
        executeSchema(db, "INSERT INTO replay_gain_nullable SELECT rowid,track_id,NULLIF(album_gain,1.0),"
            "NULLIF(album_peak,1.0),NULLIF(track_gain,1.0),NULLIF(track_peak,1.0) FROM replay_gain");
        executeSchema(db, "DROP TABLE replay_gain");
        executeSchema(db, "ALTER TABLE replay_gain_nullable RENAME TO replay_gain");
    }

    /* verify persisted queue and views before advancing the schema version. */
    executeSchema(db, "SELECT track_id FROM last_session_play_queue ORDER BY id LIMIT 0");
    executeSchema(db, "SELECT * FROM tracks_view LIMIT 0");
    executeSchema(db, "SELECT * FROM extended_metadata LIMIT 0");
    requireSchema(LocalLibraryService::CreateIndexes(db));
    setVersion(db, DATABASE_VERSION);
}

void LocalLibraryService::CreateDatabase(db::Connection& db) {
    executeSchema(db, "BEGIN IMMEDIATE");
    try {
        createSchema(db);
        executeSchema(db, "COMMIT");
    }
    catch (...) {
        db.Execute("ROLLBACK");
        throw;
    }
}

static bool executeAll(db::Connection& db, std::initializer_list<const char*> statements) {
    bool okay = true;
    for (const auto* sql : statements) {
        if (db.Execute(sql) != db::Okay) {
            okay = false;
        }
    }
    return okay;
}

bool LocalLibraryService::CreateIndexes(db::Connection &db) {
    return executeAll(db,
        {
            "CREATE INDEX IF NOT EXISTS paths_index ON paths (path)",

            "CREATE INDEX IF NOT EXISTS genre_index ON genres (sort_order)",
            "CREATE INDEX IF NOT EXISTS artist_index ON artists (sort_order)",
            "CREATE INDEX IF NOT EXISTS artist_name_index ON artists (name)",
            "CREATE INDEX IF NOT EXISTS genre_name_index ON genres (name)",
            "CREATE INDEX IF NOT EXISTS directory_name_index ON directories (name)",
            "CREATE INDEX IF NOT EXISTS album_index ON albums (sort_order)",
            "CREATE INDEX IF NOT EXISTS replay_gain_track_index ON replay_gain (track_id)",
            "CREATE INDEX IF NOT EXISTS thumbnail_index ON thumbnails (filesize)",

            "CREATE INDEX IF NOT EXISTS trackgenre_index1 ON track_genres (track_id,genre_id)",
            "CREATE INDEX IF NOT EXISTS trackgenre_index2 ON track_genres (genre_id,track_id)",
            "CREATE INDEX IF NOT EXISTS trackartist_index1 ON track_artists (track_id,artist_id)",
            "CREATE INDEX IF NOT EXISTS trackartist_index2 ON track_artists (artist_id,track_id)",
            "CREATE INDEX IF NOT EXISTS trackmeta_index1 ON track_meta (track_id,meta_value_id)",
            "CREATE INDEX IF NOT EXISTS trackmeta_index2 ON track_meta (meta_value_id,track_id)",
            "CREATE INDEX IF NOT EXISTS metakey_index1 ON meta_keys (name)",
            "CREATE INDEX IF NOT EXISTS metakey_index2 ON meta_keys (id, name)",
            "CREATE INDEX IF NOT EXISTS metavalues_index1 ON meta_values (meta_key_id)",
            "CREATE INDEX IF NOT EXISTS metavalues_key_content_index ON meta_values (meta_key_id, content)",
            "CREATE INDEX IF NOT EXISTS metavalues_index2 ON meta_values (content)",
            "CREATE INDEX IF NOT EXISTS metavalues_index3 ON meta_values (id, meta_key_id, content)",
            "CREATE INDEX IF NOT EXISTS metavalues_index4 ON meta_values (id, content)",

            "CREATE INDEX IF NOT EXISTS tracks_external_id_index ON tracks (external_id)",
            "CREATE INDEX IF NOT EXISTS tracks_filename_index ON tracks (filename)",
            "CREATE INDEX IF NOT EXISTS tracks_album_index ON tracks (album_id)",
            /* Cover genre-to-artist browsing, including source-scoped catalogs. */
            "CREATE INDEX IF NOT EXISTS tracks_genre_browse_index ON tracks (visual_genre_id, visible, source_id, visual_artist_id)",
            "CREATE INDEX IF NOT EXISTS tracks_dirty_index ON tracks (id, filename, filesize, filetime)",
            "CREATE INDEX IF NOT EXISTS tracks_external_id_filetime_index ON tracks (external_id, filetime)",
            "CREATE INDEX IF NOT EXISTS tracks_by_source_index ON tracks (id, external_id, filename, source_id)",

            "CREATE INDEX IF NOT EXISTS playlist_tracks_order_index ON playlist_tracks (playlist_id,sort_order)",
            "CREATE INDEX IF NOT EXISTS playlist_tracks_index_1 ON playlist_tracks "
            "(track_external_id,playlist_id,sort_order)",
            "CREATE INDEX IF NOT EXISTS playlist_tracks_index_2 ON playlist_tracks (track_external_id,sort_order)",
            "CREATE INDEX IF NOT EXISTS playlist_tracks_index_3 ON playlist_tracks (track_external_id)",
        });
}

bool LocalLibraryService::InvalidateTrackMetadata(db::Connection& db) {
    return executeAll(db, {
        "UPDATE tracks SET filetime=0",
        "DELETE FROM track_meta;",
        "DELETE FROM meta_keys;",
        "DELETE FROM meta_values;",
    });
}
