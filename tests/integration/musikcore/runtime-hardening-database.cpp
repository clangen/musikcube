#include "runtime-hardening-cases.h"
#include <musikcore/musikcore.hpp>
#include "../../support/check.h"
#include "../../support/host-wakeup.h"
#include <musikcore/library/LocalLibraryService.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <future>
#include <sqlite3.h>
#include <musikcore/db/Connection.h>
#include <musikcore/db/Statement.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Settings.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>

namespace runtime_tests {
    using namespace musik::core;

    /* use the same isolated library in separate processes so process-local
    migration flags cannot accidentally make a restart test pass. */
    static std::string migrationFilename() {
        const auto encoded = (std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)) / "1" / "musik.db").u8string();
        return std::string(reinterpret_cast<const char*>(encoded.data()), encoded.size());
    }

    /* inspect committed state through a private-cache WAL reader. joining the
    legacy shared cache could block the very completion write being tested. */
    static int readMigrationValue(const char* sql) {
        sqlite3* raw = nullptr;
        const auto opened = sqlite3_open_v2(migrationFilename().c_str(), &raw, SQLITE_OPEN_READONLY | SQLITE_OPEN_PRIVATECACHE, nullptr);
        const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(raw, sqlite3_close);
        if (!TEST_CHECK(opened == SQLITE_OK)) {
            return -1;
        }
        sqlite3_busy_timeout(raw, 2000);
        sqlite3_stmt* statement = nullptr;
        const auto prepared = sqlite3_prepare_v2(raw, sql, -1, &statement, nullptr);
        const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> owned(statement, sqlite3_finalize);
        if (!TEST_CHECK(prepared == SQLITE_OK && sqlite3_step(statement) == SQLITE_ROW)) {
            return -1;
        }
        return sqlite3_column_int(statement, 0);
    }

    /* seed fixed migration/failure state without adding test-only core APIs. */
    static bool editMigrationDatabase(const char* sql) {
        sqlite3* raw = nullptr;
        const auto opened = sqlite3_open_v2(migrationFilename().c_str(), &raw, SQLITE_OPEN_READWRITE, nullptr);
        const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(raw, sqlite3_close);
        return TEST_CHECK(opened == SQLITE_OK) &&
            TEST_CHECK(sqlite3_exec(raw, sql, nullptr, nullptr, nullptr) == SQLITE_OK);
    }

    /* migrate without Indexer, then exit while the required scan remains pending.
    a current-schema fixture with an older version exercises the real v6->v14
    migration path without duplicating its full historical schema in tests. */
    bool prepareMigration() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_LIBRARY;
        {
            api::Context fresh(options);
        }
        if (!editMigrationDatabase("UPDATE version SET version=6;"
            "INSERT INTO replay_gain(track_id,track_gain,track_peak) VALUES(575757,-6,1.0)")) {
            return false;
        }
        {
            api::Context migrated(options);
            mc_indexer_state state = MC_INDEXER_IDLE;
            if (!TEST_CHECK(mc_library_indexer_get_state(migrated.Get(), migrated.GetDefaultLocalLibrary().Get(), &state) ==
                MC_ERROR_UNSUPPORTED))
            {
                return false;
            }
        }
        return TEST_CHECK(readMigrationValue("SELECT version FROM version") == 16) &&
            TEST_CHECK(readMigrationValue("SELECT track_gain=-6 AND track_peak IS NULL FROM replay_gain WHERE track_id=575757") == 1) &&
            TEST_CHECK(readMigrationValue("SELECT count(*) FROM pending_migration_scan") == 1);
    }

    /* start only Indexer and let startup resume pending work, without an explicit
    scan request. a failed completion write must preserve the marker for another
    process; successful retry must clear it in the committed scan transaction. */
    bool resumeMigration(MigrationFailure failure) {
        const bool failCompletion = failure == MigrationFailure::Completion;
        const bool failMetadata = failure == MigrationFailure::Metadata;
        if (failCompletion) {
            if (!editMigrationDatabase(
                "CREATE TABLE migration_scan_attempts(count INTEGER);"
                "INSERT INTO migration_scan_attempts VALUES(0);"
                "CREATE TRIGGER defer_migration_scan BEFORE DELETE ON pending_migration_scan BEGIN "
                "UPDATE migration_scan_attempts SET count=count+1;"
                "SELECT RAISE(FAIL, 'test completion failure'); END;"))
            {
                return false;
            }
        }
        else if (!editMigrationDatabase("DROP TRIGGER IF EXISTS defer_migration_scan")) {
            return false;
        }

        if (failMetadata && !editMigrationDatabase(
            "UPDATE tracks SET album_id=0;"
            "CREATE TRIGGER reject_metadata BEFORE UPDATE OF album_id ON tracks BEGIN "
            "SELECT RAISE(FAIL, 'test metadata write failure'); END;"))
        {
            return false;
        }
        if (!failCompletion && !failMetadata &&
            !editMigrationDatabase("DROP TRIGGER IF EXISTS reject_metadata"))
        {
            return false;
        }

        const auto trackCount = readMigrationValue("SELECT count(*) FROM tracks");
        if (!TEST_CHECK(trackCount >= 0) || (failMetadata && !TEST_CHECK(trackCount > 0))) {
            return false;
        }

        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_INDEXER;
        options.flags = MC_CONTEXT_ENABLE_LOGGING;
        /* the startup scan can finish before we can subscribe. its completion
        log stays queued until the host dispatches it. */
        std::string completion;
        options.log_user_data = &completion;
        options.log = [](void* data, mc_log_level, mc_string_view tag, mc_string_view message) {
            if (api::AsStringView(tag) == "LocalLibraryService" && api::AsStringView(message).starts_with("migration scan ")) {
                *static_cast<std::string*>(data) = api::AsStringView(message);
            }
        };
        api::Context context(options);
        while (completion.empty()) {
            if (!TEST_CHECK(context.WaitAndDispatch() == MC_OK)) {
                return false;
            }
        }
        if (!TEST_CHECK(completion.starts_with(failCompletion || failMetadata
                ? "migration scan pending retry"
                : "migration scan completed")))
        {
            return false;
        }
        if (!TEST_CHECK(context.Shutdown() == MC_OK) ||
            !TEST_CHECK(readMigrationValue("SELECT count(*) FROM pending_migration_scan") ==
                (failCompletion || failMetadata ? 1 : 0)))
        {
            return false;
        }
        if (failCompletion) {
            return TEST_CHECK(readMigrationValue("SELECT count FROM migration_scan_attempts") > 0);
        }
        const auto unrefreshed = readMigrationValue("SELECT count(*) FROM tracks WHERE COALESCE(album_id, 0)=0");
        return TEST_CHECK(readMigrationValue("SELECT count(*) FROM tracks") == trackCount) &&
            TEST_CHECK(unrefreshed == (failMetadata ? trackCount : 0));
    }

    /* once completed, a fresh scanner stays stopped until a caller requests work;
    the migration marker must not cause a perpetual scan on every startup. */
    bool verifyMigrationComplete() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_INDEXER;
        api::Context context(options);
        return TEST_CHECK(context.GetDefaultLocalLibrary().IndexerState(context) == MC_INDEXER_STOPPED) &&
            TEST_CHECK(readMigrationValue("SELECT count(*) FROM pending_migration_scan") == 0);
    }

    static bool checkPlaylistCommit() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        api::Context context(options);
        auto writer = api::Library::OpenLocal(context, api::ReadPath(MC_PATH_DATA) + "/commit", api::LibraryAccess::ReadWrite);
        context.SetLibrary(writer);
        if (!TEST_CHECK(context.Dispatch() == MC_OK)) {
            return false;
        }
        unsigned events = 0;
        auto listener = context.RegisterPlaylistListener([&](const mc_playlist_event&) {
            ++events;
        });
        auto local = std::static_pointer_cast<library::LocalLibraryService>(writer.Get()->instance->Service());
        /* veto the final commit after every statement has succeeded. */
        const auto veto = [&](bool reject) {
            return local->Dispatcher().Call([&] {
                const auto fail = +[](void*) {
                    return 1;
                };
                sqlite3_commit_hook(local->GetConnection().NativeHandle(), reject ? fail : nullptr, nullptr);
                return MC_OK;
            });
        };
        mc_result status = MC_ERROR_INTERNAL;
        int64_t id = -1;
        const auto complete = [&](mc_result result, int64_t saved, std::string_view) {
            status = result;
            id = saved;
        };
        const auto create = [&] {
            return context.Wait(writer.SavePlaylistByIds(context, 0, "commit", {}, complete));
        };
        if (!TEST_CHECK(veto(true) == MC_OK && create() == MC_OK) ||
            !TEST_CHECK(status == MC_ERROR_IO && id == 0 && events == 0) ||
            !TEST_CHECK(veto(false) == MC_OK && create() == MC_OK) ||
            !TEST_CHECK(status == MC_OK && id > 0 && events == 1))
        {
            return false;
        }
        const auto saved = id;
        const auto remove = [&] {
            return context.Wait(writer.DeletePlaylist(context, saved, complete));
        };
        return TEST_CHECK(veto(true) == MC_OK && remove() == MC_OK) &&
            TEST_CHECK(status == MC_ERROR_IO && id == 0 && events == 1) &&
            TEST_CHECK(veto(false) == MC_OK && remove() == MC_OK) &&
            TEST_CHECK(status == MC_OK && id == saved && events == 2);
    }

    bool checkWriteTransactions() {
        if (!checkPlaylistCommit()) {
            return false;
        }
        const auto filename = std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)) / "transactions.db";
        db::Connection first, second;
        if (!TEST_CHECK(first.Open(filename.string()) == db::Okay && second.Open(filename.string()) == db::Okay)) {
            return false;
        }
        sqlite3_busy_timeout(second.NativeHandle(), 1);
        bool refused = false;
        {
            db::ScopedTransaction held(first);
            try {
                db::ScopedTransaction blocked(second);
            }
            catch (const std::runtime_error&) {
                refused = true;
            }
        }
        if (!TEST_CHECK(refused && sqlite3_get_autocommit(second.NativeHandle())) ||
            !TEST_CHECK(second.Execute("PRAGMA foreign_keys=ON") == db::Okay) ||
            !TEST_CHECK(second.Execute("CREATE TABLE parent(id INTEGER PRIMARY KEY)") == db::Okay) ||
            !TEST_CHECK(second.Execute("CREATE TABLE child(id REFERENCES parent(id) DEFERRABLE INITIALLY DEFERRED)") == db::Okay))
        {
            return false;
        }
        bool commitFailed = false;
        {
            db::ScopedTransaction invalid(second);
            if (!TEST_CHECK(second.Execute("INSERT INTO child VALUES (1)") == db::Okay)) {
                return false;
            }
            commitFailed = !invalid.Commit();
        }
        db::Statement children("SELECT COUNT(*) FROM child", second);
        return TEST_CHECK(commitFailed && sqlite3_get_autocommit(second.NativeHandle())) &&
            TEST_CHECK(children.Step() == db::Row && children.ColumnInt64(0) == 0);
    }

    /* independent read snapshots must see committed WAL data while the indexer
    keeps an uncommitted write open, even with legacy shared-cache mode enabled. */
    bool checkReadIsolation() {
        const auto path = std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)) / "musik.db";
        const auto text = path.u8string();
        const std::string filename(reinterpret_cast<const char*>(text.data()), text.size());
        sqlite3* writer = nullptr;
        sqlite3_enable_shared_cache(1);
        if (!TEST_CHECK(sqlite3_open_v2(filename.c_str(), &writer,
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_SHAREDCACHE, nullptr) == SQLITE_OK))
        {
            sqlite3_close(writer);
            return false;
        }
        struct Writer {
            sqlite3* database;
            /* release the transaction even when the reader assertion fails. */
            ~Writer() {
                sqlite3_exec(database, "ROLLBACK", nullptr, nullptr, nullptr);
                sqlite3_close(database);
                sqlite3_enable_shared_cache(0);
            }
        } owned { writer };
        if (!TEST_CHECK(sqlite3_exec(writer,
            "PRAGMA journal_mode=WAL;"
            "CREATE TABLE IF NOT EXISTS replay_gain(track_id INTEGER PRIMARY KEY, track_gain REAL, track_peak REAL, album_gain REAL, album_peak REAL);"
            "CREATE TABLE tracks(id INTEGER PRIMARY KEY, title TEXT, visible INTEGER, album_id INTEGER, "
            "visual_artist_id INTEGER, visual_genre_id INTEGER);"
            "CREATE TABLE albums(id INTEGER PRIMARY KEY, name TEXT);"
            "CREATE TABLE artists(id INTEGER PRIMARY KEY, name TEXT);"
            "CREATE TABLE genres(id INTEGER PRIMARY KEY, name TEXT);"
            "INSERT INTO tracks(id,title,visible) VALUES(1, 'committed', 1);"
            "BEGIN IMMEDIATE; UPDATE tracks SET title='uncommitted' WHERE id=1;",
            nullptr, nullptr, nullptr) == SQLITE_OK))
        {
            return false;
        }
        const std::unique_ptr<test_host_event, decltype(&test_host_event_destroy)> event(
            test_host_event_create(), test_host_event_destroy);
        struct Completion {
            bool done = false;
            bool matched = false;
            std::string_view expected;
        } state;
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        options.wakeup = test_host_event_signal;
        options.wakeup_user_data = event.get();
        api::Context context(options);
        const auto rootText = path.parent_path().u8string();
        const std::string root(reinterpret_cast<const char*>(rootText.data()), rootText.size());
        mc_library* raw = nullptr;
        if (!TEST_CHECK(mc_library_open_local(context.Get(), root.c_str(), MC_LIBRARY_READ_ONLY, &raw) == MC_OK)) {
            return false;
        }
        api::Library library(raw);
        const auto callback = [](mc_result status, mc_track_page* page, const mc_error*, void* data) {
            auto& state = *static_cast<Completion*>(data);
            state.matched = status == MC_OK &&
                api::AsStringView(mc_track_page_get_string(page, 0, 0)) == state.expected;
            state.done = true;
            mc_track_page_destroy(&page);
        };
        auto query = mc_track_query MC_TRACK_QUERY_DEFAULT;
        const auto read = [&](std::string_view expected) -> bool {
            state = { false, false, expected };
            mc_request_id request = 0;
            if (!TEST_CHECK(mc_library_query_tracks_async(context.Get(), library.Get(), &query,
                callback, &state, &request) == MC_OK))
            {
                return false;
            }
            while (!state.done) {
                if (!TEST_CHECK(test_host_event_wait(event.get())) || !TEST_CHECK(context.Dispatch() == MC_OK)) {
                    return false;
                }
            }
            return TEST_CHECK(state.matched);
        };

        /* A second read on the same library must see the writer's new committed snapshot. */
        return read("committed") &&
            TEST_CHECK(sqlite3_exec(writer, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK) &&
            read("uncommitted");
    }

    bool checkIndependentLibraryWorkers() {
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        api::Context context(options);
        const auto first = api::ReadPath(MC_PATH_DATA) + "/first";
        const auto second = api::ReadPath(MC_PATH_DATA) + "/second";
        api::Library::OpenLocal(context, first, api::LibraryAccess::ReadWrite);
        api::Library::OpenLocal(context, second, api::LibraryAccess::ReadWrite);

        for (const auto access : { api::LibraryAccess::ReadOnly, api::LibraryAccess::ReadWrite }) {
            std::promise<void> entered;
            std::promise<void> release;
            bool firstDone = false;
            bool secondDone = false;
            mc_request_id held = 0;
            {
                auto library = api::Library::OpenLocal(context, first, access);
                /* hold the first library before its query starts. ctest bounds
                the process if the second library queues behind the first. */
                auto& worker = library.Get()->instance->Dispatcher();
                if (!TEST_CHECK(worker.Post([&] {
                        entered.set_value();
                        release.get_future().wait();
                    }) == MC_OK))
                {
                    return false;
                }
                held = library.QueryTracks(context, {}, [&](mc_result status, api::TrackPage, std::string_view) {
                    firstDone = status == MC_OK;
                });
                entered.get_future().wait();
            }

            /* both requests outlive the handles that started them. */
            const auto ready = api::Library::OpenLocal(context, second, access).QueryTracks(
                context, {}, [&](mc_result status, api::TrackPage, std::string_view) {
                    secondDone = status == MC_OK;
                });
            const bool independent = context.Wait(ready) == MC_OK && secondDone && !firstDone;
            release.set_value();
            if (!TEST_CHECK(independent && context.Wait(held) == MC_OK && firstDone)) {
                return false;
            }
        }
        return true;
    }

    bool checkLockedReadShutdown() {
        using namespace std::chrono;
        const auto directory = api::ReadPath(MC_PATH_DATA);
        const auto filename = std::filesystem::u8path(directory) / "musik.db";
        std::unique_ptr<sqlite3, decltype(&sqlite3_close)> writer(nullptr, sqlite3_close);
        sqlite3* raw = nullptr;
        const auto opened = sqlite3_open(filename.string().c_str(), &raw);
        writer.reset(raw);
        if (!TEST_CHECK(opened == SQLITE_OK && sqlite3_exec(writer.get(),
            "PRAGMA journal_mode=DELETE;"
            "CREATE TABLE IF NOT EXISTS replay_gain(track_id INTEGER PRIMARY KEY, track_gain REAL, track_peak REAL, album_gain REAL, album_peak REAL);"
            "CREATE TABLE tracks(id INTEGER PRIMARY KEY, title TEXT, visible INTEGER);"
            "BEGIN EXCLUSIVE;",
            nullptr, nullptr, nullptr) == SQLITE_OK))
        {
            return false;
        }

        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        std::optional<mc_result> status;
        api::Context context(options);
        auto library = api::Library::OpenLocal(context, directory, api::LibraryAccess::ReadOnly);
        library.QueryTracks(context, {}, [&](mc_result result, api::TrackPage, std::string_view) {
            status = result;
        });

        /* hold the lock through shutdown; a normal read cannot finish first. */
        const auto started = steady_clock::now();
        return TEST_CHECK(context.Shutdown() == MC_OK) &&
            TEST_CHECK(status == MC_ERROR_CANCELLED) &&
            TEST_CHECK(steady_clock::now() - started < seconds(2));
    }

    /* failed opens and corrupt schemas must not publish a partial engine or
    strand the single-context slot; retry after repairing the same directory. */
    bool checkDatabaseFailure() {
        /* both connections must use the same SQLite runtime so the test
        exercises contention even on systems with process-wide file locks. */
        const auto locked = api::ReadPath(MC_PATH_DATA) + "/locked";
        auto minimal = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        minimal.services = MC_SERVICE_NONE;
        {
            api::Context setup(minimal);
            api::Library::OpenLocal(setup, locked, api::LibraryAccess::ReadWrite);
        }
        api::Context retry(minimal);
        /* exercise the write transaction, initial schema read and WAL switch. */
        constexpr const char* locks[] = {
            "BEGIN IMMEDIATE",
            "PRAGMA locking_mode=EXCLUSIVE; BEGIN EXCLUSIVE",
            "PRAGMA journal_mode=DELETE; BEGIN EXCLUSIVE",
            "PRAGMA journal_mode=DELETE; BEGIN; SELECT count(*) FROM sqlite_master",
        };
        for (const auto* sql : locks) {
            db::Connection blocker;
            if (!TEST_CHECK(blocker.Open(locked + "/musik.db") == db::Okay) ||
                !TEST_CHECK(sqlite3_exec(blocker.NativeHandle(), sql, nullptr, nullptr, nullptr) == SQLITE_OK))
            {
                return false;
            }
            mc_library* writer = nullptr;
            const auto started = std::chrono::steady_clock::now();
            const auto status = mc_library_open_local(retry.Get(), locked.c_str(), MC_LIBRARY_READ_WRITE, &writer);
            if (!TEST_CHECK(status == MC_ERROR_BUSY && !writer) ||
                !TEST_CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(2)))
            {
                return false;
            }
        }
        api::Library::OpenLocal(retry, locked, api::LibraryAccess::ReadWrite);

        const auto filename = std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)) / "1" / "musik.db";
        auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_ALL;
        std::filesystem::create_directories(filename);
        mc_context* context = nullptr;
        /* each library-owning subset must roll back independently, including
        library-only startup where no plugin session exists to clean up. */
        for (auto services : { MC_SERVICE_LIBRARY, MC_SERVICE_INDEXER, MC_SERVICE_PLAYBACK, MC_SERVICE_ALL }) {
            options.services = services;
            const auto result = mc_context_create(&options, &context, nullptr);
            const bool rejected = result == MC_ERROR_IO && !context;
            mc_context_destroy(&context);
            if (!TEST_CHECK(rejected)) {
                return false;
            }
        }
        options.services = MC_SERVICE_ALL;
        std::filesystem::remove_all(filename);
        {
            std::ofstream corrupt(filename, std::ios::binary);
            corrupt << "this is not a SQLite database";
        }
        auto result = mc_context_create(&options, &context, nullptr);
        const bool corruptionRejected = result == MC_ERROR_IO && !context;
        mc_context_destroy(&context);
        if (!TEST_CHECK(corruptionRejected)) {
            return false;
        }
        std::filesystem::remove(filename);

        /* a failed migration must preserve the original library and version. */
        {
            mc_context_options seed = MC_CONTEXT_OPTIONS_DEFAULT;
            seed.services = MC_SERVICE_LIBRARY;
            api::Context original(seed);
        }
        {
            sqlite3* raw = nullptr;
            const auto opened = sqlite3_open(filename.string().c_str(), &raw);
            const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(raw, sqlite3_close);
            if (!TEST_CHECK(opened == SQLITE_OK && sqlite3_exec(database.get(),
                "UPDATE version SET version=9; DROP TABLE library_identity;"
                "DROP TABLE pending_migration_scan;"
                "CREATE TABLE library_identity(id INTEGER PRIMARY KEY, unexpected INTEGER);",
                nullptr, nullptr, nullptr) == SQLITE_OK))
            {
                return false;
            }
        }
        result = mc_context_create(&options, &context, nullptr);
        const bool schemaRejected = result == MC_ERROR_IO && !context;
        mc_context_destroy(&context);
        if (!TEST_CHECK(schemaRejected)) {
            return false;
        }
        {
            sqlite3* raw = nullptr;
            const auto opened = sqlite3_open(filename.string().c_str(), &raw);
            const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> database(raw, sqlite3_close);
            int original = 0;
            if (!TEST_CHECK(opened == SQLITE_OK && sqlite3_exec(database.get(),
                "SELECT version FROM version WHERE version=9 AND EXISTS "
                "(SELECT 1 FROM sqlite_master WHERE name='tracks') AND NOT EXISTS "
                "(SELECT 1 FROM sqlite_master WHERE name='pending_migration_scan');",
                [](void* data, int, char**, char**) {
                    ++*static_cast<int*>(data);
                    return 0;
                }, &original, nullptr) == SQLITE_OK && original == 1))
            {
                return false;
            }
            if (!TEST_CHECK(sqlite3_exec(database.get(),
                "DROP TABLE library_identity;",
                nullptr, nullptr, nullptr) == SQLITE_OK))
            {
                return false;
            }
        }
        {
            api::Context recovered(options);
            if (!TEST_CHECK(recovered.GetLibrary().has_value())) {
                return false;
            }
        }

        /* the source UUID matches but the track was deleted while the app was closed. */
        {
            auto localOnly = options;
            localOnly.services = MC_SERVICE_LIBRARY;
            api::Context source(localOnly);
            std::ofstream session(std::filesystem::u8path(api::ReadPath(MC_PATH_DATA)) / "playback-session.json");
            session << nlohmann::json {
                { "version", 2 },
                { "sources", { source.GetLibraryStatus().uuid } },
                { "tracks", { { 0, 9999 } } },
                { "index", 0 },
                { "position", 1.0 },
            };
            if (!TEST_CHECK(session.good())) {
                return false;
            }
        }
        api::Context restored(options);
        auto queue = restored.GetPlayback().Queue();
        while (queue && queue->Size() && !queue->Tracks().Id(0)) {
            if (!TEST_CHECK(restored.WaitAndDispatch() == MC_OK)) {
                return false;
            }
            queue = restored.GetPlayback().Queue();
        }
        return TEST_CHECK(queue && queue->Size() == 0);
    }
}
