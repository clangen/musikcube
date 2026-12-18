#include <musikcore/musikcore.hpp>
#include <sqlite3.h>
#include <cstdio>
#include <filesystem>
#include <future>
#include <stdexcept>
#include <string>

using namespace musik::core::api;

namespace {
    constexpr int64_t trackId = 1;

    void require(bool passed, const char* detail) {
        if (!passed) {
            throw std::runtime_error(detail);
        }
    }

    mc_context_options options() {
        mc_context_options result = MC_CONTEXT_OPTIONS_DEFAULT;
        result.services = MC_SERVICE_NONE;
        return result;
    }

    TrackRef track(Context& context) {
        return context.GetLibrary()->MakeTrackList(&trackId, 1).Ref(0);
    }

    void verify(const char* directory, uint32_t rating, const char* name) {
        bool found = false;
        bool listed = false;
        Context context(options());
        context.SetLibrary(Library::OpenLocalWritable(context, directory));
        auto read = track(context).Read(
            context, { MC_TRACK_FIELD_RATING }, [&](mc_result result, TrackPage page, std::string_view) {
                found = result == MC_OK && page.Track(0).Rating() == rating;
            });
        require(context.Wait(read) == MC_OK && found, "wrong persisted rating");

        auto list = context.GetLibrary()->ListPlaylists(
            context, [&](mc_result result, std::vector<PlaylistEntry> rows, std::string_view) {
                listed = result == MC_OK && rows.size() == 1 && rows.front().name == name;
            });
        require(context.Wait(list) == MC_OK && listed, "wrong persisted playlist");
    }

    namespace fs = std::filesystem;

    std::string utf8(const fs::path& path) {
        const auto bytes = path.u8string();
        return std::string(bytes.begin(), bytes.end());
    }

    void rejectDatabase(const fs::path& directory, const char* schema, const char* verify) {
        fs::create_directory(directory);
        const auto filename = utf8(directory / "musik.db");
        sqlite3* database = nullptr;
        require(sqlite3_open(filename.c_str(), &database) == SQLITE_OK, "could not create test database");
        /* leave committed data in the WAL to exercise recovery on open. */
        sqlite3_db_config(database, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr);
        const auto created = sqlite3_exec(database, schema, nullptr, nullptr, nullptr);
        require(sqlite3_close(database) == SQLITE_OK && created == SQLITE_OK, "could not seed test database");

        Context context(options());
        mc_library* handle = nullptr;
        const auto status = mc_library_open_local_writable(context.Get(), utf8(directory).c_str(), &handle);
        require(status == MC_ERROR_UNSUPPORTED && !handle, "unrecognized or newer database accepted");
        require(sqlite3_open(filename.c_str(), &database) == SQLITE_OK, "could not inspect rejected database");
        bool preserved = false;
        const auto checked = sqlite3_exec(database, verify, [](void* result, int, char**, char**) {
            *static_cast<bool*>(result) = true;
            return 0;
        }, &preserved, nullptr);
        require(sqlite3_close(database) == SQLITE_OK && checked == SQLITE_OK && preserved, "rejected database changed");
        context.SetLibrary(Library::OpenLocalWritable(context, utf8(directory / "retry")));
    }

    void reopenWriter(const fs::path& root) {
        Context context(options());
        const auto path = root / "reopen";
        Library::OpenLocalWritable(context, utf8(path));
        require(!context.GetLibrary(), "opening unexpectedly selected the writer");
        auto reopened = Library::OpenLocalWritable(context, utf8(path / "."));
        context.SetLibrary(reopened);
        require(context.GetLibrary().has_value(), "lost access after releasing the first handle");
    }

    void concurrentOpen(const fs::path& root, const char* first) {
        std::promise<void> ready;
        std::promise<void> start;
        auto open = [&](std::string path, bool existing) {
            Context context(options());
            if (existing) {
                ready.set_value();
                start.get_future().wait();
            }
            else {
                ready.get_future().wait();
                start.set_value();
            }
            context.SetLibrary(Library::OpenLocalWritable(context, path));
        };
        auto existing = std::async(std::launch::async, open, first, true);
        auto fresh = std::async(std::launch::async, open, utf8(root / "fresh"), false);
        fresh.get();
        existing.get();
    }

    void retainedWriter(const char* first, const char* second) {
        int events = 0;
        bool saved = false;
        Context context(options());
        const auto writer = Library::OpenLocalWritable(context, first);
        context.SetLibrary(Library::OpenLocalReadOnly(second));
        auto listener = context.RegisterPlaylistListener([&](const mc_playlist_event&) {
            ++events;
        });
        auto request = writer.SavePlaylistByIds(
            context, 0, "unselected", { trackId }, [&](mc_result status, int64_t, std::string_view) {
                saved = status == MC_OK;
            });
        require(context.Wait(request) == MC_OK && saved && context.Dispatch() == MC_OK && !events,
            "unselected writer notified the selected library");
    }

#ifndef _WIN32
    void redirectedWriter(const fs::path& root, const char* first, const char* second) {
        const auto alias = root / "alias";
        fs::create_directory_symlink(fs::u8path(first), alias);
        Context context(options());
        context.SetLibrary(Library::OpenLocalWritable(context, utf8(alias)));
        auto original = track(context);
        fs::remove(alias);
        fs::create_directory_symlink(fs::u8path(second), alias);
        bool readOriginal = false;
        const auto request =
            original.Read(context, { MC_TRACK_FIELD_RATING }, [&](mc_result result, TrackPage page, std::string_view) {
                readOriginal = result == MC_OK && page.Track(0).Rating() == 2;
            });
        require(context.Wait(request) == MC_OK && readOriginal, "reader followed a changed symlink");
        Context other(options());
        mc_library* duplicate = nullptr;
        require(mc_library_open_local_writable(other.Get(), first, &duplicate) == MC_ERROR_BUSY && !duplicate,
            "changed symlink released the original writer");
        other.SetLibrary(Library::OpenLocalWritable(other, second));
    }
#endif

    void exercise(const char* first, const char* second) {
        int ratings = 0;
        int playlists = 0;
        int leftEvents = 0;
        int rightEvents = 0;
        bool found = false;
        Context a(options());
        Context b(options());
        mc_library* invalid = nullptr;
        require(mc_library_open_local_writable(a.Get(), "", &invalid) == MC_ERROR_INVALID_ARGUMENT && !invalid,
            "empty directory accepted");
        require(mc_library_open_local_writable(a.Get(), "\xFF", &invalid) == MC_ERROR_INVALID_ARGUMENT && !invalid,
            "malformed UTF-8 directory accepted");
        const auto linked = fs::u8path(second).parent_path() / "linked";
        fs::create_directory(linked);
        fs::create_hard_link(fs::u8path(first) / "musik.db", linked / "musik.db");
        require(mc_library_open_local_writable(b.Get(), utf8(linked).c_str(), &invalid) == MC_ERROR_UNSUPPORTED && !invalid,
            "writable hard link accepted");
        fs::remove(linked / "musik.db");
        auto leftLibrary = Library::OpenLocalWritable(a, first);
        require(!a.GetLibrary(), "opening a writer unexpectedly selected it");
        a.SetLibrary(leftLibrary);
        require(mc_library_open_local_writable(a.Get(), second, &invalid) == MC_ERROR_BUSY && !invalid,
            "second writer in one context admitted");
        const auto alias = std::string(first) + "/.";
        require(mc_library_open_local_writable(b.Get(), alias.c_str(), &invalid) == MC_ERROR_BUSY && !invalid,
            "duplicate writer admitted");
        b.SetLibrary(Library::OpenLocalWritable(b, second));
        auto leftListener = a.RegisterPlaylistListener([&](const mc_playlist_event&) {
            ++leftEvents;
        });
        auto rightListener = b.RegisterPlaylistListener([&](const mc_playlist_event&) {
            ++rightEvents;
        });
        const auto original = track(a);
        mc_request_id rejected = 1;
        const auto ignore = [](mc_result, const mc_error*, void*) {
        };
        const auto foreign = mc_track_set_rating_async(b.Get(), original.Get(), 5, ignore, nullptr, &rejected);
        require(foreign == MC_ERROR_INVALID_ARGUMENT && !rejected, "foreign track accepted");
        const auto discard = [](mc_result, mc_track_page* page, const mc_error*, void*) {
            mc_track_page_destroy(&page);
        };
        const auto wrongRead =
            mc_track_ref_read_async(b.Get(), original.Get(), nullptr, 0, discard, nullptr, &rejected);
        require(wrongRead == MC_ERROR_INVALID_ARGUMENT && !rejected, "foreign track read accepted");
        require(mc_context_set_library(b.Get(), a.GetLibrary()->Get()) == MC_ERROR_INVALID_ARGUMENT,
            "foreign library selected");

        auto rated = [&](mc_result result, std::string_view) {
            ratings += result == MC_OK;
        };
        /* a retained handle still belongs to its original context even
        when the user is inspecting a different library. */
        a.SetLibrary(Library::OpenLocalReadOnly(second));
        auto left = original.SetRating(a, 2, rated);
        auto right = track(b).SetRating(b, 4, rated);
        require(a.Wait(left) == MC_OK && b.Wait(right) == MC_OK && ratings == 2, "rating writes failed");

        a.SetLibrary(leftLibrary);

        /* a separate reader can inspect the live database without acquiring a writer. */
        Context reader(options());
        auto inspect = Library::OpenLocalReadOnly(first);
        auto readOnly = inspect.MakeTrackList(&trackId, 1).Ref(0);
        const auto read =
            readOnly.Read(reader, { MC_TRACK_FIELD_RATING }, [&](mc_result result, TrackPage page, std::string_view) {
                found = result == MC_OK && page.Track(0).Rating() == 2;
            });
        require(reader.Wait(read) == MC_OK && found, "reader could not see the committed rating");
        const auto denied = mc_track_set_rating_async(reader.Get(), readOnly.Get(), 5, ignore, nullptr, &rejected);
        require(denied == MC_ERROR_UNSUPPORTED && !rejected, "read-only handle accepted a write");

        auto saved = [&](mc_result result, int64_t id, std::string_view) {
            playlists += result == MC_OK && id > 0;
        };
        left = a.GetLibrary()->SavePlaylistByIds(a, 0, "left", { trackId }, saved);
        right = b.GetLibrary()->SavePlaylistByIds(b, 0, "right", { trackId }, saved);
        require(a.Wait(left) == MC_OK && a.Dispatch() == MC_OK && leftEvents == 1 && !rightEvents,
            "playlist notification escaped the first dispatcher");
        require(a.Close() == MC_OK, "first context failed to close");
        require(b.Wait(right) == MC_OK && playlists == 2, "closing first context lost the second write");
        require(b.Dispatch() == MC_OK && rightEvents == 1 && leftEvents == 1, "wrong playlist notification count");
        require(mc_context_set_library(b.Get(), leftLibrary.Get()) == MC_ERROR_INVALID_ARGUMENT,
            "closed library transferred to a new owner");
        verify(first, 2, "left");
        require(b.Wait(track(b).SetRating(b, 3, rated)) == MC_OK && ratings == 3, "surviving writer failed");
        require(b.Close() == MC_OK, "second context failed to close");
        verify(second, 3, "right");

        /* the default engine can outlive an independent writer and vice versa. */
        auto defaults = options();
        defaults.services = MC_SERVICE_LIBRARY;
        defaults.flags = MC_CONTEXT_START_LOCAL;
        Context engine(defaults);
        Context tab(options());
        tab.SetLibrary(Library::OpenLocalWritable(tab, second));
        require(mc_library_open_local_writable(engine.Get(), second, &invalid) == MC_ERROR_UNSUPPORTED && !invalid,
            "a configured engine admitted another writer");
        require(reader.Close() == MC_OK, "reader failed to close");
        mc_context* duplicate = nullptr;
        require(mc_context_create(&defaults, &duplicate, nullptr) == MC_ERROR_BUSY && !duplicate,
            "reader released the default engine reservation");
        require(engine.Close() == MC_OK && tab.Wait(track(tab).SetRating(tab, 4, rated)) == MC_OK && ratings == 4,
            "default engine shutdown interrupted another writer");
    }
}

int main(int argc, char** argv) {
    try {
        require(argc == 3, "expected two fixture directories");
        const auto root = fs::u8path(argv[2]).parent_path();
        concurrentOpen(root, argv[1]);
        exercise(argv[1], argv[2]);
        reopenWriter(root);
        rejectDatabase(root / "future",
            "PRAGMA journal_mode=WAL; CREATE TABLE version(version INTEGER); INSERT INTO version VALUES(999);"
            "CREATE TABLE tracks(id INTEGER, filename TEXT, filetime INTEGER);"
            "CREATE TABLE playlist_tracks(playlist_id INTEGER);"
            "CREATE VIEW tracks_view AS SELECT 999 AS marker;",
            "SELECT 1 FROM version, tracks_view WHERE version=999 AND marker=999");
        rejectDatabase(root / "foreign",
            "CREATE TABLE version(version INTEGER); INSERT INTO version VALUES(2);"
            "CREATE TABLE albums(id INTEGER PRIMARY KEY, artist TEXT); INSERT INTO albums VALUES(1,'original');",
            "SELECT 1 FROM version, albums WHERE version=2 AND artist='original'");
        retainedWriter(argv[1], argv[2]);
#ifndef _WIN32
        redirectedWriter(root, argv[1], argv[2]);
#endif
        return 0;
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
