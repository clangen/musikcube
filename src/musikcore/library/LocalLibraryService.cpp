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
#include "LibraryUuid.h"
#include "musikcore/common/Filesystem.h"

#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/config.h>
#include <musikcore/common/Contract.h>
#include <musikcore/library/QueryBase.h>
#include <musikcore/library/query/ConfiguredPathsQuery.h>
#include <musikcore/library/query/SqliteTrackReader.h>
#include <musikcore/library/query/MigrationScanQuery.h>
#include <musikcore/support/Common.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Settings.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/IndexerSourceId.h>
#include <musikcore/message.hpp>
#include <musikcore/debug.h>

#include <future>
#include <mutex>
#include <set>
#include <initializer_list>
#include <limits>
#include <filesystem>

static const std::string TAG = "LocalLibraryService";

using musik::core::sdk::fs::pathToUtf8;

namespace fs = std::filesystem;

using namespace musik::core;
using namespace musik::core::library;
using namespace musik::core::runtime;
using namespace std::chrono;

#define DATABASE_VERSION 16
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
        QueryCompletedMessage(IMessageTarget* target, LocalQueryPtr query, Callback callback)
        : Message(target, MESSAGE_QUERY_COMPLETED, 0, 0)
        , query(std::move(query))
        , callback(std::move(callback)) {}

        LocalQueryPtr query;
        Callback callback;
};

/* resolving an old path can block on an unrelated offline volume. identify
only the candidate and keep filesystem calls outside the reservation lock. */
using DatabaseIdentity = std::pair<uint64_t, uint64_t>;

static DatabaseIdentity databaseIdentity(const fs::path& file) {
#ifdef _WIN32
    const auto handle = CreateFileW(file.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        throw fs::filesystem_error(
            "Could not open library for identification", file, std::error_code(GetLastError(), std::system_category()));
    }
    BY_HANDLE_FILE_INFORMATION info {};
    const bool identified = GetFileInformationByHandle(handle, &info);
    const auto error = GetLastError();
    const auto closed = CloseHandle(handle);
    musik::contract::Assert(closed, "could not close library identification handle");
    if (!identified) {
        throw fs::filesystem_error("Could not identify library", file, std::error_code(error, std::system_category()));
    }
    return { info.dwVolumeSerialNumber, (uint64_t { info.nFileIndexHigh } << 32) | info.nFileIndexLow };
#else
    struct stat info {};
    if (::stat(file.c_str(), &info) != 0) {
        throw fs::filesystem_error("Could not identify library", file, std::error_code(errno, std::generic_category()));
    }
    return { static_cast<uint64_t>(info.st_dev), static_cast<uint64_t>(info.st_ino) };
#endif
}

/* only the file reservation is process-wide. keep it until the database
closes, including when an open fails halfway through a migration. */
class LocalLibraryService::Writer {
public:
    explicit Writer(DatabaseIdentity file) {
        std::lock_guard lock(mutex);
        const auto [position, inserted] = files.insert(file);
        if (!inserted) {
            throw std::system_error(
                std::make_error_code(std::errc::device_or_resource_busy), "Library already open for writing");
        }
        this->entry = position;
    }

    Writer(const Writer&) = delete;

    ~Writer() {
        std::lock_guard lock(mutex);
        files.erase(this->entry);
    }

    Writer& operator=(const Writer&) = delete;

    bool Matches(DatabaseIdentity file) const { return *this->entry == file; }

private:
    inline static std::mutex mutex;
    inline static std::set<DatabaseIdentity> files;
    decltype(files)::iterator entry;
};

static fs::path databaseFile(const fs::path& directory, mc_library_access access) {
    if (access == MC_LIBRARY_READ_WRITE) {
        fs::create_directories(directory);
    }
    const auto file = fs::weakly_canonical(directory / "musik.db");
    /* hard links give the same database separate SQLite journals. check even
    when this context already owns the writer under a different name. */
    if (fs::is_regular_file(file) && fs::hard_link_count(file) > 1) {
        throw std::system_error(std::make_error_code(std::errc::not_supported), "Library database has hard links");
    }
    return file;
}

LocalLibraryService::Shared LocalLibraryService::Open(
    const char* directory, mc_library_access access, DispatcherPtr owner, bool enableIndexer,
    std::span<const Shared> writers)
{
    const auto file = databaseFile(fs::absolute(sdk::fs::pathFromUtf8(directory)), access);
    if (fs::exists(file)) {
        const auto identity = databaseIdentity(file);
        for (const auto& local : writers) {
            if (local->writer->Matches(identity)) {
                return local;
            }
        }
    }
    else if (access == MC_LIBRARY_READ_WRITE_EXISTING) {
        throw std::system_error(std::make_error_code(std::errc::no_such_file_or_directory), "Missing library");
    }
    auto local = Shared(new LocalLibraryService(directory, pathToUtf8(file), std::move(owner), Scope::Context, access));

    local->uuid = CreateDatabase(local->db, writers, access);
    local->Start(enableIndexer);
    return local;
}

fs::path LocalLibraryService::DefaultDirectory(Settings& settings) {
    const auto directoryId = std::max(1, settings.GetInt(prefs::keys::DefaultLocalLibraryId, 1));
    return sdk::fs::pathFromUtf8(GetDataDirectory(false)) / std::to_string(directoryId);
}

LocalLibraryService::Shared LocalLibraryService::OpenConfigured(DispatcherPtr owner, Scope scope, bool enableIndexer) {
    const auto settings = Settings::ForComponent(prefs::components::Settings);
    const auto file = databaseFile(DefaultDirectory(*settings), MC_LIBRARY_READ_WRITE);
    auto local = Shared(new LocalLibraryService(
        "default-local-library", pathToUtf8(file), std::move(owner), scope, MC_LIBRARY_READ_WRITE));
    local->uuid = CreateDatabase(local->db);
    local->Start(enableIndexer);
    return local;
}

LocalLibraryService::LocalLibraryService(
    std::string name, std::string filename, DispatcherPtr owner, Scope scope, mc_library_access access)
: LibraryService(owner->Queue().get(), scope)
, owner(std::move(owner))
, filename(std::move(filename))
, name(std::move(name))
{
    unsigned options = db::Connection::NoWait;
    if (access == MC_LIBRARY_READ_WRITE_EXISTING) {
        options |= db::Connection::NoCreate;
    }
    if (this->db.Open(this->filename, options) != db::Okay ||
        sqlite3_db_readonly(this->db.NativeHandle(), "main") != 0)
    {
        throw fs::filesystem_error("Could not open writable library database", sdk::fs::pathFromUtf8(this->filename),
            std::make_error_code(this->db.IsBusy() ? std::errc::device_or_resource_busy : std::errc::io_error));
    }
    /* a new file has an identity only after SQLite creates it. */
    this->writer = std::make_unique<Writer>(databaseIdentity(sdk::fs::pathFromUtf8(this->filename)));
}

void LocalLibraryService::Start(bool enableIndexer) {
    this->reader = query::SqliteTrackReader::OpenForWriter(this->db.NativeHandle());
    musik::debug::info(TAG, "opened library " + this->name);

    if (enableIndexer) {
        this->indexer = std::make_unique<core::Indexer>(*this, this->hasPaths);
        this->sources = this->indexer->GetSources();
    }
    else {
        /* without an indexer the saved paths cannot change during this open. */
        query::ConfiguredPathsQuery paths;
        if (!paths.Run(this->db)) {
            throw std::system_error(
                std::make_error_code(this->db.IsBusy() ? std::errc::device_or_resource_busy : std::errc::io_error),
                "Could not read library paths");
        }
        this->hasPaths = paths.GetResult();
    }

    sqlite3_busy_timeout(this->db.NativeHandle(), db::Connection::DefaultBusyTimeoutMs);
    if (this->dispatcher.StartWorker() != MC_OK) {
        throw std::system_error(std::make_error_code(std::errc::io_error), "Could not start library worker");
    }
    this->messageQueue->Register(this);
}

LocalLibraryService::~LocalLibraryService() {
    this->Close();
}

const std::string& LocalLibraryService::Name() {
    return this->name;
}

void LocalLibraryService::Close() {
    if (this->writer) {
        this->indexer.reset();
        const auto stopped = this->dispatcher.Shutdown();
        musik::contract::Assert(stopped == MC_OK, "library worker failed to stop");
        this->messageQueue->Unregister(this);
        this->reader.reset();
        /* retained handles may still hold a reader when the writer closes. */
        this->db.Checkpoint();
        const auto closed = this->db.Close();
        musik::contract::Assert(closed == db::Okay, "writable library database failed to close");
        this->writer.reset();
    }
}

void LocalLibraryService::ResumePendingMigrationScan() {
    if (!this->indexer) {
        return;
    }

    /* this startup query must not notify the host about a library that
    could still fail to open. */
    query::MigrationScanQuery pending;
    const auto status = this->dispatcher.Call([&] {
        return pending.Run(this->db) ? MC_OK : MC_ERROR_IO;
    });
    if (status != MC_OK) {
        throw std::system_error(std::make_error_code(std::errc::io_error), "Could not read pending migration scan");
    }
    this->indexer->StartPendingSourceScans();
    if (pending.IsPending()) {
        const auto scheduled = this->indexer->Schedule(MC_INDEXER_SCAN_ALL, [this](mc_result result) {
            if (result == MC_OK) {
                musik::debug::info(TAG, "migration scan completed for " + this->name);
            }
            else {
                musik::debug::warning(TAG, "migration scan pending retry for " + this->name);
            }
        });
        if (scheduled != MC_OK) {
            throw std::system_error(std::make_error_code(std::errc::io_error), "Could not schedule pending migration scan");
        }
    }
}

std::string LocalLibraryService::GetLibraryDirectory() {
    return pathToUtf8(musik::core::sdk::fs::pathFromUtf8(this->filename).parent_path() / "");
}

bool LocalLibraryService::OwnsDatabase(const fs::path& directory) const {
    const auto file = directory / "musik.db";
    return fs::exists(file) && this->writer->Matches(databaseIdentity(file));
}

mc_result LocalLibraryService::OpenIndexerDatabase(db::Connection& connection, unsigned options) const {
    const auto fail = [&](mc_result result) {
        const auto closed = connection.Close();
        musik::contract::Assert(closed == db::Okay, "could not close the indexer database after a failed open");
        return result;
    };
    try {
        /* a volume can disappear and another one can mount at its old path.
        check before touching SQLite, then rule out a rename during open. */
        const auto file = sdk::fs::pathFromUtf8(this->filename);
        if (!this->writer->Matches(databaseIdentity(file))) {
            return MC_ERROR_IO;
        }
        if (connection.Open(this->filename, options | db::Connection::NoCreate) != db::Okay) {
            return fail(connection.IsBusy() ? MC_ERROR_BUSY : MC_ERROR_IO);
        }
        int moved = 0;
        const auto status = sqlite3_file_control(connection.NativeHandle(), "main", SQLITE_FCNTL_HAS_MOVED, &moved);
        if (moved || (status != SQLITE_OK && status != SQLITE_NOTFOUND) ||
            !this->writer->Matches(databaseIdentity(file)))
        {
            return fail(MC_ERROR_IO);
        }
        return MC_OK;
    }
    catch (const fs::filesystem_error&) {
        return fail(MC_ERROR_IO);
    }
}

bool LocalLibraryService::Enqueue(QueryPtr query, Callback callback) {
    return this->EnqueueAndWait(query, 0LL, callback);
}

bool LocalLibraryService::EnqueueAndWait(QueryPtr query, size_t timeoutMs, Callback callback) {
    auto command = std::dynamic_pointer_cast<LocalQuery>(query);
    if (!command) {
        return false;
    }

    auto run = [this, command, callback = std::move(callback)] {
        musik::debug::info(TAG, "running " + command->Name());
        command->Run(this->db);
        if (command->GetOptions() & LocalQuery::SuppressCompletionBroadcast) {
            if (callback) {
                callback(command);
            }
        }
        else {
            this->messageQueue->Post(std::make_shared<QueryCompletedMessage>(this, command, callback));
        }
        return MC_OK;
    };

    if (timeoutMs == kWaitIndefinite) {
        return this->dispatcher.Call(run) == MC_OK;
    }
    if (timeoutMs == 0) {
        return this->dispatcher.Post(std::move(run)) == MC_OK;
    }

    auto task = std::make_shared<std::packaged_task<mc_result()>>(std::move(run));
    auto result = task->get_future();
    if (this->dispatcher.Post([task] { (*task)(); }) != MC_OK) {
        return false;
    }
    result.wait_for(milliseconds(timeoutMs));
    return true;
}

LibraryService::IResourceLocator& LocalLibraryService::GetResourceLocator() {
    return sResourceLocator;
}

void LocalLibraryService::ProcessMessage(musik::core::runtime::IMessage &message) {
    if (message.Type() == MESSAGE_QUERY_COMPLETED) {
        auto& completed = static_cast<QueryCompletedMessage&>(message);
        this->QueryCompleted.Publish(completed.query.get());
        if (completed.callback) {
            completed.callback(completed.query);
        }
    }
}

musik::core::Indexer* LocalLibraryService::Indexer() {
    return this->indexer.get();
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

static int schemaVersion(db::Connection& db, mc_library_access access = MC_LIBRARY_READ_WRITE) {
    {
        db::Statement existing("SELECT 1 FROM sqlite_master WHERE name NOT GLOB 'sqlite_*' LIMIT 1", db);
        const auto step = existing.Step();
        if (step == db::Done) {
            if (access == MC_LIBRARY_READ_WRITE_EXISTING) {
                throw std::system_error(std::make_error_code(std::errc::not_supported), "Empty library database");
            }
            return DATABASE_VERSION;
        }
        requireSchema(step == db::Row);
    }

    /* older libraries predate the version table. a version number alone
    cannot identify a musikcube database. */
    if (!hasColumn(db, "tracks", "id") || !hasColumn(db, "tracks", "filename") ||
        !hasColumn(db, "tracks", "filetime") || !hasColumn(db, "playlist_tracks", "playlist_id"))
    {
        throw std::system_error(std::make_error_code(std::errc::not_supported), "Unrecognized library schema");
    }

    if (!hasColumn(db, "version", "version")) {
        /* a current library without its version metadata must never run
        the destructive v1 migration. */
        if (!hasColumn(db, "tracks", "rating")) {
            return 1;
        }
        throw std::system_error(std::make_error_code(std::errc::not_supported), "Missing library version");
    }

    db::Statement statement("SELECT version, typeof(version) = 'integer' FROM version", db);
    const auto step = statement.Step();
    requireSchema(step == db::Row || step == db::Done);
    if (step == db::Row && statement.ColumnInt64(1)) {
        const auto version = statement.ColumnInt64(0);
        if (version >= 1 && version <= DATABASE_VERSION && statement.Step() == db::Done) {
            return static_cast<int>(version);
        }
    }
    throw std::system_error(std::make_error_code(std::errc::not_supported), "Invalid or unsupported library version");
}

static void createSchema(db::Connection& db) {
    /* check again under the write transaction before changing any tables. */
    const auto lastVersion = schemaVersion(db);

    /* the marker commits with destructive migrations and survives hosts that
    open libraries without indexing services. schema creation itself needs no scan. */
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

    /* manual playlists have no definition. delete the associated rules even
    when the parent is removed outside the normal playlist query. */
    executeSchema(db,
        "CREATE TABLE IF NOT EXISTS smart_playlists ("
        "playlist_id INTEGER PRIMARY KEY,"
        "definition TEXT NOT NULL,"
        "revision INTEGER NOT NULL CHECK(revision>0))");
    executeSchema(db,
        "CREATE TRIGGER IF NOT EXISTS delete_smart_playlist AFTER DELETE ON playlists BEGIN "
        "DELETE FROM smart_playlists WHERE playlist_id=OLD.id; END");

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

    /* older libraries can already contain some migration columns. */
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

    if (lastVersion < 15) {
        executeSchema(db, "DROP TABLE IF EXISTS last_session_play_queue");
    }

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

    executeSchema(db, "SELECT * FROM tracks_view LIMIT 0");
    executeSchema(db, "SELECT * FROM extended_metadata LIMIT 0");
    requireSchema(LocalLibraryService::CreateIndexes(db));
    setVersion(db, DATABASE_VERSION);
}

static std::string databaseUuid(db::Connection& db) {
    executeSchema(db, "CREATE TABLE IF NOT EXISTS library_identity ("
        "id INTEGER PRIMARY KEY CHECK(id=1), uuid TEXT NOT NULL)");
    db::Statement read("SELECT uuid FROM library_identity", db);
    const auto result = read.Step();
    requireSchema(result == db::Row || result == db::Done);
    if (result == db::Row) {
        std::string uuid(read.ColumnTextView(0));
        requireSchema(IsLibraryUuid(uuid) && read.Step() == db::Done);
        return uuid;
    }

    /* generate an RFC 9562 version 4 UUID once, inside the schema transaction. */
    unsigned char bytes[16];
    sqlite3_randomness(sizeof(bytes), bytes);
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    constexpr char hex[] = "0123456789abcdef";
    std::string uuid;
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            uuid += '-';
        }
        uuid += hex[bytes[i] >> 4];
        uuid += hex[bytes[i] & 15];
    }
    db::Statement insert("INSERT INTO library_identity (id, uuid) VALUES (1, ?)", db);
    insert.BindText(0, uuid);
    requireSchema(insert.Step() == db::Done);
    return uuid;
}

std::string LocalLibraryService::CreateDatabase(
    db::Connection& db, std::span<const Shared> writers, mc_library_access access)
{
    std::string uuid;
    try {
        /* check the schema before changing persistent settings such as WAL mode. */
        schemaVersion(db, access);
        requireSchema(sqlite3_exec(db.NativeHandle(),
            "PRAGMA page_size=4096; PRAGMA auto_vacuum=0; PRAGMA journal_mode=WAL;",
            nullptr, nullptr, nullptr) == SQLITE_OK);
        executeSchema(db, "BEGIN IMMEDIATE");
        createSchema(db);
        uuid = databaseUuid(db);
        /* two copies of a database can have the same UUID. a saved queue
        could then resolve to either copy. roll back this copy's migrations. */
        for (const auto& writer : writers) {
            if (writer->Uuid() == uuid) {
                throw std::system_error(std::make_error_code(std::errc::device_or_resource_busy),
                    "A different library with the same UUID is already open");
            }
        }
        executeSchema(db, "COMMIT");
    }
    catch (...) {
        const bool busy = db.IsBusy();
        /* SQLite may already have rolled back after an I/O failure. */
        if (!sqlite3_get_autocommit(db.NativeHandle())) {
            const auto status = db.Execute("ROLLBACK");
            musik::contract::Assert(status == db::Okay, "library migration rollback failed");
        }
        if (busy) {
            throw std::system_error(std::make_error_code(std::errc::device_or_resource_busy), "Library database is busy");
        }
        throw;
    }
    sqlite3_exec(db.NativeHandle(), "PRAGMA optimize", nullptr, nullptr, nullptr);
    return uuid;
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
            /* Cover genre-to-artist browsing, including source-scoped libraries. */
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
