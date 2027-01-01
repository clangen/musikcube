#include <app/util/AsyncCallbackScope.h>
#include <musikcore/musikcore.hpp>
#include <sqlite3.h>

#include <cstdio>

extern "C" void MC_CALL query_test_wakeup(void*);
extern "C" int query_test_wait_for_wakeup(unsigned count);
extern "C" void query_test_release_wakeup();

namespace {
    using namespace musik::core::api;

    /* Create an isolated library with a known title and the same track ID as the other library. */
    bool seed(const std::string& directory, const char* title) {
        sqlite3* raw = nullptr;
        const auto status = sqlite3_open((directory + "/musik.db").c_str(), &raw);
        const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
        if (status != SQLITE_OK ||
            sqlite3_exec(db.get(),
                "CREATE TABLE IF NOT EXISTS replay_gain(track_id INTEGER PRIMARY KEY, track_gain REAL, track_peak REAL, album_gain REAL, album_peak REAL);"
                "CREATE TABLE IF NOT EXISTS tracks (id INTEGER PRIMARY KEY, title TEXT, visible INTEGER,"
                " duration INTEGER, album_id INTEGER, visual_artist_id INTEGER, visual_genre_id INTEGER,"
                " disc INTEGER, track INTEGER);"
                "CREATE TABLE IF NOT EXISTS albums (id INTEGER PRIMARY KEY, name TEXT);"
                "CREATE TABLE IF NOT EXISTS artists (id INTEGER PRIMARY KEY, name TEXT);"
                "CREATE TABLE IF NOT EXISTS genres (id INTEGER PRIMARY KEY, name TEXT);"
                "INSERT OR IGNORE INTO albums VALUES (1, 'Album');"
                "INSERT OR IGNORE INTO artists VALUES (1, 'Artist');"
                "INSERT OR IGNORE INTO genres VALUES (1, 'Genre');",
                nullptr, nullptr, nullptr) != SQLITE_OK) {
            return false;
        }

        sqlite3_stmt* statement = nullptr;
        const auto prepared = sqlite3_prepare_v2(db.get(),
            "INSERT OR REPLACE INTO tracks VALUES (7, ?1, 1, 1, 1, 1, 1, 1, 1)", -1, &statement, nullptr);
        const std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> insert(statement, sqlite3_finalize);
        return prepared == SQLITE_OK && sqlite3_bind_text(insert.get(), 1, title, -1, SQLITE_STATIC) == SQLITE_OK &&
            sqlite3_step(insert.get()) == SQLITE_DONE;
    }

    /* Use matching IDs in two libraries to expose stale rendering or accidental retargeting that distinct
       IDs would hide. */
    bool checkSwitch(const char* origin, const char* destination) {
        constexpr auto originTitle = "Origin";
        constexpr auto destinationTitle = "Destination";
        if (!seed(origin, originTitle) || !seed(destination, destinationTitle)) {
            return false;
        }

        auto generation = std::make_unique<musik::cube::AsyncCallbackScope>();
        TrackList initial;
        TrackRef reference;
        TrackList visible;
        TrackPage resolved;
        unsigned switchedLibrary = 0;
        unsigned closedView = 0;
        unsigned rendered = 0;
        unsigned wakes = 0;

        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.services = MC_SERVICE_NONE;
        options.wakeup = query_test_wakeup;
        Context context(options);
        if (context.GetLibrary()) {
            return false;
        }
        context.SetLibrary(Library::OpenLocal(context, origin, LibraryAccess::ReadOnly));
        const auto pinned = context.GetLibrary();
        if (!pinned) {
            return false;
        }
        query_test_release_wakeup();

        context.OpenTrackSearch(TrackSearch{ { originTitle } },
            [&](mc_result status, TrackList result, std::string_view) {
                if (status == MC_OK) {
                    initial = std::move(result);
                }
            });
        if (!query_test_wait_for_wakeup(++wakes) || context.Dispatch() != MC_OK || initial.Size() != 1) {
            return false;
        }
        reference = initial.Ref(0);

        const auto search = [&](std::string_view title) {
            const auto token = generation->CurrentToken();
            return context.OpenTrackSearch(TrackSearch{ { title } },
                [&, token](mc_result status, TrackList result, std::string_view) {
                    if (!token.IsCurrent()) {
                        if (status == MC_OK) ++closedView;
                        return;
                    }
                    if (status == MC_ERROR_CANCELLED && !result.Size()) {
                        ++switchedLibrary;
                        return;
                    }
                    ++rendered;
                    visible = std::move(result);
                });
        };

        /* Hold delivery until the old query is ready and cancellation can no longer win. */
        const auto old = search(originTitle);
        if (!query_test_wait_for_wakeup(++wakes)) {
            return false;
        }
        if (context.Cancel(old) != MC_ERROR_NOT_FOUND) {
            return false;
        }
        /* The old search used the selected library. No caller-side invalidation is needed. */
        context.SetLibrary(Library::OpenLocal(context, destination, LibraryAccess::ReadOnly));
        if (context.Dispatch() != MC_OK || switchedLibrary != 1 || rendered != 0 || visible) {
            return false;
        }

        TrackPage pinnedPage;
        pinned->QueryTracks(context, { { originTitle }, { MC_TRACK_FIELD_TITLE } },
            [&](mc_result status, TrackPage page, std::string_view) {
                if (status == MC_OK) {
                    pinnedPage = std::move(page);
                }
            });
        if (!query_test_wait_for_wakeup(++wakes) || context.Dispatch() != MC_OK ||
            pinnedPage.Size() != 1 || pinnedPage.Track(0).Title() != originTitle) {
            return false;
        }

        search(destinationTitle);
        if (!query_test_wait_for_wakeup(++wakes) || context.Dispatch() != MC_OK ||
            switchedLibrary != 1 || rendered != 1 || visible.Size() != 1 || visible.Id(0) != reference.Id()) {
            return false;
        }

        const TrackRange range { 0, 1, { MC_TRACK_FIELD_TITLE } };
        const auto receivePage = [&](mc_result status, TrackPage page, std::string_view) {
            if (status == MC_OK) {
                resolved = std::move(page);
            }
        };
        visible.Read(context, range, receivePage);
        if (!query_test_wait_for_wakeup(++wakes) || context.Dispatch() != MC_OK ||
            resolved.Size() != 1 || resolved.Track(0).Title() != destinationTitle) {
            return false;
        }

        /* Both libraries contain the same track ID. Resolve the reference after releasing the old handle. */
        resolved = {};
        reference.Read(context, { MC_TRACK_FIELD_TITLE }, receivePage);
        if (!query_test_wait_for_wakeup(++wakes) || context.Dispatch() != MC_OK ||
            resolved.Size() != 1 || resolved.Track(0).Title() != originTitle) {
            return false;
        }

        resolved = {};
        initial.Read(context, range, receivePage);
        initial = {};
        if (!query_test_wait_for_wakeup(++wakes) || context.Dispatch() != MC_OK ||
            resolved.Size() != 1 || resolved.Track(0).Title() != originTitle) {
            return false;
        }

        /* A ready callback also loses permission to update a destroyed view. */
        context.ClearLibrary();
        if (context.GetLibrary()) {
            return false;
        }
        context.SetLibrary(Library::OpenLocal(context, destination, LibraryAccess::ReadOnly));
        search(destinationTitle);
        if (!query_test_wait_for_wakeup(++wakes)) {
            return false;
        }
        generation.reset();
        return context.Shutdown() == MC_OK && switchedLibrary == 1 && closedView == 1 && rendered == 1;
    }
}

/* Run the two-library switch scenario using independently supplied fixture directories. */
int main(int argc, char** argv) {
    try {
        if (argc == 3 && checkSwitch(argv[1], argv[2])) {
            return 0;
        }
        std::fputs("Library switch contract failed\n", stderr);
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "Library switch failed: %s\n", error.what());
    }
    return 1;
}
