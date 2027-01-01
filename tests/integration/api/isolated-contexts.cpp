#include <musikcore/musikcore.hpp>
#include <sqlite3.h>
#include <cstdio>
#include <filesystem>
#include <future>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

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
        context.SetLibrary(Library::OpenLocal(context, directory, LibraryAccess::ReadWrite));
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
        fs::create_directories(directory);
        const auto filename = utf8(directory / "musik.db");
        sqlite3* database = nullptr;
        require(sqlite3_open(filename.c_str(), &database) == SQLITE_OK, "could not create test database");
        /* leave committed data in the WAL to exercise recovery on open. */
        sqlite3_db_config(database, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr);
        const auto created = sqlite3_exec(database, schema, nullptr, nullptr, nullptr);
        require(sqlite3_close(database) == SQLITE_OK && created == SQLITE_OK, "could not seed test database");

        Context context(options());
        mc_library* handle = nullptr;
        const auto status = mc_library_open_local(context.Get(), utf8(directory).c_str(), MC_LIBRARY_READ_WRITE, &handle);
        require(status == MC_ERROR_UNSUPPORTED && !handle, "unrecognized or newer database accepted");
        require(sqlite3_open(filename.c_str(), &database) == SQLITE_OK, "could not inspect rejected database");
        bool preserved = false;
        const auto checked = sqlite3_exec(database, verify, [](void* result, int, char**, char**) {
            *static_cast<bool*>(result) = true;
            return 0;
        }, &preserved, nullptr);
        require(sqlite3_close(database) == SQLITE_OK && checked == SQLITE_OK && preserved, "rejected database changed");
        context.SetLibrary(Library::OpenLocal(context, utf8(directory / "retry"), LibraryAccess::ReadWrite));
    }

    void sharedWriter(const fs::path& root) {
        Context context(options());
        const auto path = root / "reopen";
        auto original = Library::OpenLocal(context, utf8(path), LibraryAccess::ReadWrite);
        require(!context.GetLibrary(), "opening unexpectedly selected the writer");
        context.SetLibrary(original);
        require(!original.GetStatus().configured && !context.GetLibraryStatus().configured,
            "empty writer without an indexer reported configured paths");
        auto other = std::async(std::launch::async, [&] {
            return Library::OpenLocal(context, utf8(path / "."), LibraryAccess::ReadWrite);
        }).get();
        original.SelectSources({});
        require(context.GetLibrary()->GetScope().Get()->sources && !other.GetScope().Get()->sources,
            "aliases must share filters and independent opens must not");
        auto alias = context.GetLibrary();
        require(alias->SameLibrary(original) && original.SameLibrary(other), "shared library identity lost");
        require(original.GetStatus().capabilities ==
            (MC_LIBRARY_CAPABILITY_READ | MC_LIBRARY_CAPABILITY_WRITE | MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS |
                MC_LIBRARY_CAPABILITY_TRACK_PREDICATES | MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS),
            "explicit writer advertised the wrong capabilities");
        alias->ClearScope();
        require(!original.GetScope().Get()->sources, "alias did not clear the selected view's filter");

        require(context.Dispatch() == MC_OK, "could not bind the dispatcher");
        int early = 0;
        int late = 0;
        auto before = context.RegisterPlaylistListener([&](const mc_playlist_event&) { ++early; });
        auto write = other.SavePlaylistByIds(context, 0, "early", {}, [](mc_result, int64_t, std::string_view) {});
        require(context.Wait(write) == MC_OK, "writer did not finish");
        auto after = context.RegisterPlaylistListener([&](const mc_playlist_event&) { ++late; });
        auto pinned = original.RegisterPlaylistListener(context, [&](const mc_playlist_event&) { ++late; });
        require(context.Dispatch() == MC_OK && early == 1 && late == 0, "late listener received an old playlist event");

        bool written = false;
        const auto save = other.SavePlaylistByIds(context, 0, "shared", {}, [&](mc_result result, int64_t, std::string_view) {
            written = result == MC_OK;
        });
        require(context.Wait(save) == MC_OK && written && early == 2 && late == 2,
            "shared writer did not notify all active listeners");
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
            context.SetLibrary(Library::OpenLocal(context, path, LibraryAccess::ReadWrite));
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
        const auto writer = Library::OpenLocal(context, first, LibraryAccess::ReadWrite);
        require(context.Dispatch() == MC_OK, "could not bind listener context");
        constexpr int listenerCount = 80;
        int background = 0;
        std::vector<Listener> pinned;
        for (int i = 0; i < listenerCount; ++i) {
            pinned.push_back(writer.RegisterPlaylistListener(context, [&](const mc_playlist_event& change) {
                if (change.type == MC_PLAYLIST_CREATED && change.payload.playlist_id > 0) {
                    ++background;
                }
            }));
        }
        const auto reader = Library::OpenLocal(context, second, LibraryAccess::ReadOnly);
        context.SetLibrary(reader);
        require(!reader.SameLibrary(writer) && reader.GetStatus().capabilities == MC_LIBRARY_CAPABILITY_READ &&
            context.GetLibraryStatus().capabilities == MC_LIBRARY_CAPABILITY_READ, "reader advertised edits");
        mc_subscription* rejected = nullptr;
        const auto ignore = [](void*, const mc_playlist_event*) {};
        require(mc_playlist_register_listener(context.Get(), reader.Get(), ignore, nullptr, &rejected) ==
            MC_ERROR_UNSUPPORTED && !rejected, "reader accepted a playlist subscription");
        auto listener = context.RegisterPlaylistListener([&](const mc_playlist_event&) {
            ++events;
        });
        auto request = writer.SavePlaylistByIds(
            context, 0, "unselected", { trackId }, [&](mc_result status, int64_t, std::string_view) {
                saved = status == MC_OK;
            });
        require(context.Wait(request) == MC_OK && saved && context.Dispatch() == MC_OK && !events,
            "unselected writer notified the selected library");
        require(background == listenerCount, "background listener missed its writer's change");
    }

#ifndef _WIN32
    void replacedDatabase(const fs::path& root) {
        const auto original = root / "original";
        const auto replacement = root / "replacement";
        const auto moved = root / "moved";
        {
            Context setup(options());
            Library::OpenLocal(setup, utf8(original), LibraryAccess::ReadWrite);
        }

        /* the copy has the same UUID. it must not receive any writes from
        the first database's indexer when it appears at the same path. */
        fs::create_directory(replacement);
        fs::copy_file(original / "musik.db", replacement / "musik.db");
        auto config = options();
        config.services = MC_SERVICE_INDEXER;
        Context context(config);
        auto local = Library::OpenLocal(context, utf8(original), LibraryAccess::ReadWriteExisting);
        fs::rename(original, moved);
        fs::rename(replacement, original);

        const auto edit = local.AddIndexerPath(context, utf8(root / "media"));
        mc_result scan = MC_ERROR_INTERNAL;
        const auto request = local.ScheduleScan(context, MC_INDEXER_SCAN_ALL, [&](mc_result result, std::string_view) {
            scan = result;
        });
        const auto waited = context.Wait(request);
        fs::rename(original, replacement);
        fs::rename(moved, original);
        require(waited == MC_OK && scan == MC_ERROR_IO, "scan followed a replacement database");
        require(
            edit == MC_ERROR_IO && local.IndexerPaths(context).empty(), "path edit followed a replacement database");

        Context reader(options());
        auto copy = Library::OpenLocal(reader, utf8(replacement), LibraryAccess::ReadWriteExisting);
        require(!copy.GetStatus().configured, "path edit added a root to a different database");
    }

    void unavailableWriter(const fs::path& root) {
        Context context(options());
        const auto path = root / "inaccessible";
        Library::OpenLocal(context, utf8(path), LibraryAccess::ReadWrite);
        const auto permissions = fs::status(path).permissions();
        /* losing access to a library volume must not break unrelated opens. */
        fs::permissions(path, fs::perms::none);
        mc_library* other = nullptr;
        const auto result =
            mc_library_open_local(context.Get(), utf8(root / "available").c_str(), MC_LIBRARY_READ_WRITE, &other);
        fs::permissions(path, permissions);
        mc_library_destroy(&other);
        require(result == MC_OK, "a previously opened directory blocked a different writer");
    }

    void redirectedWriter(const fs::path& root, const char* first, const char* second) {
        const auto alias = root / "alias";
        fs::create_directory_symlink(fs::u8path(first), alias);
        Context context(options());
        context.SetLibrary(Library::OpenLocal(context, utf8(alias), LibraryAccess::ReadWrite));
        auto original = track(context);
        fs::remove(alias);
        fs::create_directory_symlink(fs::u8path(second), alias);
        bool readOriginal = false;
        const auto request =
            original.Read(context, { MC_TRACK_FIELD_RATING }, [&](mc_result result, TrackPage page, std::string_view) {
                readOriginal = result == MC_OK && page.Track(0).Rating() == 2;
            });
        require(context.Wait(request) == MC_OK && readOriginal, "reader followed a changed symlink");
        auto reopened = Library::OpenLocal(context, first, LibraryAccess::ReadWrite);
        bool shared = false;
        const auto read = reopened.MakeTrackList(&trackId, 1).Ref(0).Read(
            context, { MC_TRACK_FIELD_RATING }, [&](mc_result result, TrackPage page, std::string_view) {
                shared = result == MC_OK && page.Track(0).Rating() == 2;
            });
        require(context.Wait(read) == MC_OK && shared, "could not reopen original path");
    }
#endif

    void exercise(const char* first, const char* second) {
        int ratings = 0;
        int playlists = 0;
        int leftEvents = 0;
        int rightEvents = 0;
        bool found = false;
        bool unexpectedRead = false;
        Context a(options());
        Context b(options());
        mc_library* invalid = nullptr;
        require(mc_library_open_local(a.Get(), "", MC_LIBRARY_READ_WRITE, &invalid) == MC_ERROR_INVALID_ARGUMENT && !invalid,
            "empty directory accepted");
        require(mc_library_open_local(a.Get(), "\xFF", MC_LIBRARY_READ_WRITE, &invalid) == MC_ERROR_INVALID_ARGUMENT && !invalid,
            "malformed UTF-8 directory accepted");
        const auto missing = fs::u8path(second).parent_path() / "missing";
        const auto openExisting = [&] {
            return mc_library_open_local(a.Get(), utf8(missing).c_str(), MC_LIBRARY_READ_WRITE_EXISTING, &invalid);
        };
        require(openExisting() == MC_ERROR_NOT_FOUND && !invalid && !fs::exists(missing),
            "opening a missing library created its directory");
        fs::create_directory(missing);
        const auto empty = missing / "musik.db";
        require(openExisting() == MC_ERROR_NOT_FOUND && !invalid && !fs::exists(empty),
            "opening a missing library created a database");
        std::ofstream(empty).close();
        require(openExisting() == MC_ERROR_UNSUPPORTED && !invalid && fs::file_size(empty) == 0,
            "opening an empty file initialized a library");

        const auto linked = fs::u8path(second).parent_path() / "linked";
        fs::create_directory(linked);
        fs::create_hard_link(fs::u8path(first) / "musik.db", linked / "musik.db");
        require(mc_library_open_local(a.Get(), utf8(linked).c_str(), MC_LIBRARY_READ_WRITE, &invalid) == MC_ERROR_UNSUPPORTED && !invalid,
            "writable hard link accepted");
        fs::remove(linked / "musik.db");
        auto leftLibrary = Library::OpenLocal(a, first, LibraryAccess::ReadWriteExisting);
        require(!a.GetLibrary(), "opening a writer unexpectedly selected it");
        a.SetLibrary(leftLibrary);
        auto rightLibrary = Library::OpenLocal(b, second, LibraryAccess::ReadWrite);
        b.SetLibrary(rightLibrary);
        require(a.Dispatch() == MC_OK && b.Dispatch() == MC_OK, "could not bind dispatchers");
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
        require(mc_track_set_rating_async(a.Get(), track(b).Get(), 4, ignore, nullptr, &rejected) ==
            MC_ERROR_INVALID_ARGUMENT && !rejected, "foreign context accepted a rating write");
        auto rated = [&](mc_result result, std::string_view) {
            ratings += result == MC_OK;
        };
        a.SetLibrary(Library::OpenLocal(a, second, LibraryAccess::ReadOnly));
        auto left = original.SetRating(a, 2, rated);
        auto right = track(b).SetRating(b, 4, rated);
        require(a.Wait(left) == MC_OK && b.Wait(right) == MC_OK && ratings == 2,
            "owner failed to update a library");

        a.SetLibrary(leftLibrary);

        /* a separate reader can inspect the live database without acquiring a writer. */
        Context reader(options());
        auto inspect = Library::OpenLocal(reader, first, LibraryAccess::ReadOnly);
        require(mc_context_set_library(a.Get(), inspect.Get()) == MC_ERROR_INVALID_ARGUMENT &&
            a.GetLibrary()->SameLibrary(leftLibrary), "foreign reader changed the selection");
        const auto unexpected = [](mc_result, mc_track_page* page, const mc_error*, void* data) {
            mc_track_page_destroy(&page);
            *static_cast<bool*>(data) = true;
        };
        auto query = mc_track_query MC_TRACK_QUERY_DEFAULT;
        rejected = 1;
        require(mc_library_query_tracks_async(a.Get(), inspect.Get(), &query, unexpected, &unexpectedRead, &rejected) ==
            MC_ERROR_INVALID_ARGUMENT && !rejected, "another context queried a live reader");
        mc_subscription* subscription = nullptr;
        require(mc_playlist_register_listener(b.Get(), leftLibrary.Get(), [](void*, const mc_playlist_event*) {},
            nullptr, &subscription) == MC_ERROR_INVALID_ARGUMENT && !subscription,
            "another context subscribed to playlist edits");
        auto readOnly = inspect.MakeTrackList(&trackId, 1).Ref(0);
        const auto read =
            readOnly.Read(reader, { MC_TRACK_FIELD_RATING }, [&](mc_result result, TrackPage page, std::string_view) {
                found = result == MC_OK && page.Track(0).Rating() == 2;
            });
        require(reader.Wait(read) == MC_OK && found, "reader could not see the committed rating");
        const auto denied = mc_track_set_rating_async(reader.Get(), readOnly.Get(), 5, ignore, nullptr, &rejected);
        require(denied == MC_ERROR_UNSUPPORTED && !rejected, "read-only handle accepted a write");
        require(reader.Close() == MC_OK && inspect.GetStatus().state == MC_LIBRARY_DISCONNECTED &&
                mc_context_set_library(a.Get(), inspect.Get()) == MC_ERROR_INVALID_ARGUMENT,
            "a read-only view survived its context or changed owners");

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
            "a retired library changed owners");
        rejected = 1;
        const char* field = MC_TRACK_FIELD_RATING;
        require(mc_track_ref_read_async(b.Get(), original.Get(), &field, 1, unexpected, &unexpectedRead, &rejected) ==
            MC_ERROR_INVALID_ARGUMENT && !rejected, "a retired track changed owners");

        b.SetLibrary(Library::OpenLocal(b, first, LibraryAccess::ReadWrite));
        found = false;
        const auto retained = track(b).Read(b, { MC_TRACK_FIELD_RATING },
            [&](mc_result result, TrackPage page, std::string_view) {
                found = result == MC_OK && page.Track(0).Rating() == 2;
            });
        require(b.Wait(retained) == MC_OK && found, "reopening the writer lost a committed rating");
        b.SetLibrary(rightLibrary);
        require(b.Wait(track(b).SetRating(b, 3, rated)) == MC_OK && ratings == 3, "surviving writer failed");
        require(b.Close() == MC_OK, "second context failed to close");
        require(!unexpectedRead, "a rejected read delivered a callback");
    }

    void readMixedRows(Context& context, const TrackList& tracks, const Library& local) {
        /* Both fixtures have track 1. Their different ratings make it visible
           if a page or cache lookup uses the selected tab for every row. */
        const size_t positions[] = { 1, 0, 1 };
        const auto selected = tracks.CopyRows(positions, 3);
        require(selected.Size() == 3 && selected.Ref(0).GetLibrary().SameLibrary(*context.GetLibrary()) &&
            selected.Ref(1).GetLibrary().SameLibrary(local) && selected.Ref(2).GetLibrary().SameLibrary(*context.GetLibrary()),
            "selection lost its order, duplicates or track libraries");

        const TrackRange range { 0, 3, { MC_TRACK_FIELD_RATING } };
        unsigned calls = 0;
        bool cancelled = false;
        const auto pending = selected.Read(context, range, [&](mc_result status, TrackPage page, std::string_view) {
            ++calls;
            cancelled = status == MC_ERROR_CANCELLED && !page;
        });
        require(context.Cancel(pending) == MC_OK && context.Wait(pending) == MC_OK && calls == 1 && cancelled,
            "cancelled mixed read returned a page or missed its completion");

        bool merged = false;
        const auto request = selected.Read(context, range, [&](mc_result status, TrackPage page, std::string_view) {
            ++calls;
            merged = status == MC_OK && page.Total() == 3 && page.Size() == 3 &&
                page.Track(0).Rating() == 4 && page.Track(1).Rating() == 2 && page.Track(2).Rating() == 4;
        });
        require(context.Wait(request) == MC_OK && calls == 2 && merged, "mixed metadata did not follow row order");
        const auto left = tracks.CachedTrack(0, range.fields);
        const auto right = tracks.CachedTrack(1, range.fields);
        require(left && right && left->Rating() == 2 && right->Rating() == 4, "mixed cache lookup crossed libraries");

        mc_request_id rejected = 1;
        const auto ignore = [](mc_result, int64_t, const mc_error*, void*) {};
        require(mc_library_save_playlist_from_tracks_async(context.Get(), context.GetLibrary()->Get(), 0,
            "mixed", selected.Get(), ignore, nullptr, &rejected) == MC_ERROR_NOT_FOUND && !rejected,
            "selected library accepted a mixed playlist");
    }

    void playbackAcrossTabs(const char* second) {
        auto config = options();
        config.services = MC_SERVICE_PLAYBACK;
        std::string savedUuid;
        {
            Context context(config);
            auto playback = context.GetPlayback();
            const auto local = context.GetLibrary();
            require(playback.UseTrack(track(context), MC_PLAYBACK_TRACK_APPEND) == MC_OK, "could not queue local track");
            const auto before = playback.Queue();
            Context reader(options());
            auto foreign = Library::OpenLocal(reader, second, LibraryAccess::ReadOnly);
            const auto rows = foreign.MakeTrackList(&trackId, 1);
            require(before && playback.UseTrack(rows.Ref(0), MC_PLAYBACK_TRACK_APPEND) == MC_ERROR_INVALID_ARGUMENT &&
                playback.ReplaceQueue(rows) == MC_ERROR_INVALID_ARGUMENT && playback.Queue()->SameEntries(*before),
                "a foreign track or result changed the play queue");
            context.SetLibrary(Library::OpenLocal(context, second, LibraryAccess::ReadWrite));
            savedUuid = context.GetLibraryStatus().uuid;
            require(savedUuid.size() == 36 && savedUuid != local->GetStatus().uuid, "missing or duplicate UUID");
            const auto after = playback.Queue();
            require(before && after && after->SameEntries(*before) && after->Size() == 1,
                "switching tabs discarded the queue");
            require(after->Tracks().Ref(0).GetLibrary().SameLibrary(*local), "queue adopted the browsing library");
            require(playback.UseTrack(track(context), MC_PLAYBACK_TRACK_APPEND) == MC_OK, "could not mix libraries");
            const auto mixed = playback.Queue();
            size_t count = 1;
            require(mixed && mixed->Size() == 2 && !mixed->Ids(count) && count == 0 &&
                mixed->Tracks().Id(0) == trackId && mixed->Tracks().Id(1) == trackId &&
                mixed->Tracks().Ref(0).GetLibrary().SameLibrary(*local) &&
                mixed->Tracks().Ref(1).GetLibrary().SameLibrary(*context.GetLibrary()),
                "equal IDs lost their distinct origins");
            readMixedRows(context, mixed->Tracks(), *local);
            require(before->Size() == 1 && playback.Remove(*before, 0) != MC_OK &&
                playback.Move(*mixed, 1, 0) == MC_OK && playback.Queue()->Tracks().Ref(1).GetLibrary().SameLibrary(*local),
                "moving a mixed row changed its library or accepted an old snapshot");
            require(playback.ClearQueue() == MC_OK &&
                playback.UseTrack(track(context), MC_PLAYBACK_TRACK_APPEND) == MC_OK,
                "could not hand the queue to the second tab");
            context.SetLibrary(context.GetDefaultLocalLibrary());
            require(playback.Queue()->Size() == 1, "closing a tab discarded its queue");
        }
        /* a UI sharing the profile can overwrite its entire session after the daemon exits. */
        const auto uiSession = fs::u8path(ReadPath(MC_PATH_DATA)) / "session.json";
        std::ofstream(uiSession) << R"({"layout":1})";
        {
            Context context(config);
            auto playback = context.GetPlayback();
            const auto waiting = playback.Queue();
            require(waiting && waiting->Size() == 1 && !waiting->Tracks().Id(0) &&
                playback.PlayQueueEntry(*waiting, 0) == MC_ERROR_NOT_FOUND, "an unavailable row became playable");
            const auto unresolved = waiting->Tracks();
            const size_t position = 0;
            mc_track_list* selected = nullptr;
            require(mc_track_list_copy_rows(unresolved.Get(), &position, 1, &selected) == MC_ERROR_NOT_FOUND &&
                !selected && !unresolved.CachedTrack(0, { MC_TRACK_FIELD_TITLE }), "an unavailable row gained an identity");
            bool placeholder = false;
            const auto read = unresolved.Read(context, { 0, 1, { MC_TRACK_FIELD_TITLE } },
                [&](mc_result status, TrackPage page, std::string_view) {
                    placeholder = status == MC_OK && page.Total() == 1 && page.Size() == 1 && !page.Id(0) &&
                        !page.Value(0, 0).data() && !page.Track(0).ReplayGain();
                });
            require(context.Wait(read) == MC_OK && placeholder, "unresolved row did not preserve its empty slot");
            const auto empty = context.GetLibrary()->MakeTrackList(nullptr, 0);
            require(playback.InsertResult(empty, MC_PLAYBACK_TRACK_APPEND) == MC_OK, "empty append failed");
        }
        {
            Context context(config);
            const auto configured = context.GetLibrary();
            const auto reopened = Library::OpenLocal(context, second, LibraryAccess::ReadWrite);
            require(reopened.GetStatus().uuid == savedUuid, "database UUID changed on reopen");
            /* the saved source can reopen in a background tab. */
            auto playback = context.GetPlayback();
            while (!playback.Queue()->Tracks().Id(0)) {
                require(context.WaitAndDispatch() == MC_OK, "restore dispatch failed");
            }
            const auto restored = playback.Queue();
            require(context.GetLibrary()->SameLibrary(*configured), "opening a saved source changed the selection");
            require(restored && restored->Size() == 1 && restored->Tracks().Ref(0).GetLibrary().SameLibrary(reopened),
                "the matching library did not recover its queue");
            require(playback.ClearQueue() == MC_OK, "could not clear restored queue");

            /* metadata for the configured library cannot arrive until the next dispatch. */
            const auto original = configured->MakeTrackList(&trackId, 1);
            require(playback.Play(original, 0) == MC_OK, "could not start the configured library");
            const auto other = reopened.MakeTrackList(&trackId, 1);
            require(playback.ReplaceQueue(reopened.MakeTrackList(nullptr, 0)) == MC_OK &&
                playback.ReplaceQueue(other) == MC_OK && playback.HotSwapQueue(other, 0) == MC_OK &&
                playback.Queue()->Tracks().Ref(0).GetLibrary().SameLibrary(reopened) &&
                playback.Queue()->CurrentIndex() == SIZE_MAX, "replacement attached a pending start to a different library");
            require(playback.ReplaceQueue(configured->MakeTrackList(nullptr, 0)) == MC_OK && playback.Queue()->Size() == 0,
                "empty result lost the playing library or added a phantom track");
            require(playback.Control(MC_PLAYBACK_STOP) == MC_OK && playback.ReplaceQueue(other) == MC_OK,
                "stopped queue did not accept a replacement");
            require(playback.ClearQueue() == MC_OK, "could not clear replacement");
        }
    }

    void mixedSession(const char* second) {
        auto config = options();
        config.services = MC_SERVICE_PLAYBACK;
        {
            Context context(config);
            require(context.GetPlayback().UseTrack(track(context), MC_PLAYBACK_TRACK_APPEND) == MC_OK,
                "could not seed the saved queue");
        }
        {
            Context context(config);
            auto playback = context.GetPlayback();
            const auto restored = playback.Queue();
            require(restored && restored->Size() == 1 && !restored->Tracks().Id(0),
                "expected a pending local track");
            /* Exit before dispatching the verification reply. Both rows belong
               to the same library, but only the newly appended one has a handle. */
            require(playback.UseTrack(track(context), MC_PLAYBACK_TRACK_APPEND) == MC_OK,
                "could not append during verification");
        }
        {
            Context context(config);
            auto playback = context.GetPlayback();
            const auto saved = playback.Queue();
            require(saved && saved->Size() == 2 && playback.ClearQueue() == MC_OK,
                "quick shutdown lost the saved queue");
            const auto local = track(context);
            context.SetLibrary(Library::OpenLocal(context, second, LibraryAccess::ReadWrite));
            const auto other = track(context);
            for (const auto* row : { &local, &other, &local, &other }) {
                require(playback.UseTrack(*row, MC_PLAYBACK_TRACK_APPEND) == MC_OK, "could not build a mixed session");
            }
        }
        {
            Context context(config);
            auto playback = context.GetPlayback();
            const auto queue = playback.Queue();
            require(queue && queue->Size() == 4 && !queue->Tracks().Id(1) && !queue->Tracks().Id(3),
                "restart omitted or misdirected saved rows");
            require(playback.Move(*queue, 1, 0) == MC_OK && playback.Remove(*playback.Queue(), 3) == MC_OK,
                "could not edit unresolved occurrences");
            while (!playback.Queue()->Tracks().Id(1)) {
                require(context.WaitAndDispatch() == MC_OK, "could not verify local rows");
            }
            const auto ready = playback.Queue();
            require(ready->Size() == 3 && !ready->Tracks().Id(0) &&
                ready->Tracks().Ref(1).GetLibrary().SameLibrary(*context.GetLibrary()) &&
                ready->Tracks().Ref(2).GetLibrary().SameLibrary(*context.GetLibrary()),
                "local verification overwrote edits to unavailable rows");
        }
        {
            Context context(config);
            auto playback = context.GetPlayback();
            const auto local = context.GetLibrary();
            const auto other = Library::OpenLocal(context, second, LibraryAccess::ReadWrite);
            context.SetLibrary(other);
            while (!playback.Queue()->Tracks().Id(0) || !playback.Queue()->Tracks().Id(1)) {
                require(context.WaitAndDispatch() == MC_OK, "could not resume mixed library verification");
            }
            const auto restored = playback.Queue();
            require(restored->Size() == 3 && restored->Tracks().Ref(0).GetLibrary().SameLibrary(other) &&
                restored->Tracks().Ref(1).GetLibrary().SameLibrary(*local) &&
                restored->Tracks().Ref(2).GetLibrary().SameLibrary(*local),
                "late restore lost the edited order or resurrected a deleted row");
            require(playback.ClearQueue() == MC_OK, "could not clear mixed session");
        }
    }

    void offlineLibrary(const fs::path& root) {
        const auto directory = root / "offline";
        const auto path = utf8(directory);
        {
            Context setup(options());
            Library::OpenLocal(setup, path, LibraryAccess::ReadWrite);
        }

        sqlite3* db = nullptr;
        require(sqlite3_open(utf8(directory / "musik.db").c_str(), &db) == SQLITE_OK &&
                sqlite3_db_config(db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr) == SQLITE_OK &&
                sqlite3_exec(db,
                    "INSERT INTO paths(id, path) VALUES(1, 'unmounted/');"
                    "INSERT INTO tracks(id, filename, path_id, rating, play_count) "
                    "VALUES(1, 'unmounted/a.flac', 1, 5, 15);"
                    "INSERT INTO pending_migration_scan VALUES(1);",
                    nullptr, nullptr, nullptr) == SQLITE_OK,
            "could not seed offline library");

        auto config = options();
        config.services = MC_SERVICE_INDEXER;
        Context context(config);
        auto local = Library::OpenLocal(context, path, LibraryAccess::ReadWriteExisting);
        const auto scan = [&] {
            mc_result outcome = MC_ERROR_INTERNAL;
            const auto request =
                local.ScheduleScan(context, MC_INDEXER_SCAN_ALL, [&](mc_result result, std::string_view) {
                    outcome = result;
                });
            require(context.Wait(request) == MC_OK && outcome == MC_OK, "offline library scan failed");
            int retained = -1;
            require(sqlite3_exec(
                        db,
                        "SELECT count(*) FROM tracks WHERE rating=5 AND play_count=15 "
                        "HAVING NOT EXISTS (SELECT 1 FROM pending_migration_scan)",
                        [](void* data, int, char** values, char**) {
                            *static_cast<int*>(data) = values[0][0] - '0';
                            return 0;
                        },
                        &retained, nullptr) == SQLITE_OK &&
                    retained >= 0,
                "migration scan did not finish");
            return retained == 1;
        };

        /* the editor opens a library before saving its cleanup preference.
        wait for the migration and a full scan while it is still unsaved. */
        require(scan(), "an unsaved library lost its offline track");
        int32_t tab = MC_DEFAULT_LOCAL_LIBRARY_ID;
        mc_library_settings settings {};
        settings.tabs = &tab;
        settings.tab_count = 1;
        settings.default_local = MC_LOCAL_LIBRARY_OPTIONS_DEFAULT;
        require(mc_library_settings_read(
                    [](void* data, const mc_library_settings* saved) {
                        static_cast<mc_library_settings*>(data)->revision = saved->revision;
                    },
                    &settings) == MC_OK,
            "could not read library settings");
        mc_saved_local_library entries[] {
            {
                .id = 1,
                .name = "Offline",
                .directory = path.c_str(),
                .options = {},
            },
            {
                .id = 2,
                .name = "Duplicate",
                .options = MC_LOCAL_LIBRARY_OPTIONS_DEFAULT,
            },
        };
        settings.locals = entries;
        settings.local_count = 1;
        require(mc_library_settings_save(&settings) == MC_OK && scan(), "disabled cleanup deleted an offline track");
#ifndef _WIN32
        const auto alias = root / "redirect";
        const auto link = utf8(alias);
        fs::create_directory_symlink(directory, alias);
        entries[0].directory = link.c_str();
        require(mc_library_settings_save(&settings) == MC_OK, "could not save library alias");
        fs::remove(alias);
        fs::create_directory_symlink(root / "indexed", alias);
        require(scan(), "redirecting the saved path enabled cleanup on the original database");
        entries[0].directory = path.c_str();
        entries[0].options.remove_missing_files = true;
        entries[1].directory = link.c_str();
        fs::remove(alias);
        fs::create_directory_symlink(directory, alias);
        settings.local_count = 2;
        require(mc_library_settings_save(&settings) == MC_OK && scan(), "ambiguous aliases enabled cleanup");
#endif
        settings.local_count = 0;
        require(mc_library_settings_save(&settings) == MC_OK && scan(), "forgetting a library enabled cleanup");
        settings.local_count = 1;
        entries[0].options.remove_missing_files = true;
        require(mc_library_settings_save(&settings) == MC_OK && !scan(), "saved cleanup preference was ignored");
        require(sqlite3_close(db) == SQLITE_OK, "could not close offline database");
    }

    void indexedLibraries(const fs::path& root, const char* first) {
        const auto path = root / "indexed";
        const auto clone = root / "duplicate";
        const auto directory = utf8(path);
        {
            Context setup(options());
            Library::OpenLocal(setup, directory, LibraryAccess::ReadWrite);
        }
        fs::create_directory(clone);
        fs::copy_file(path / "musik.db", clone / "musik.db");
        /* opening the duplicate would normally recreate this index. */
        const auto copy = utf8(clone / "musik.db");
        sqlite3* db = nullptr;
        require(sqlite3_open(copy.c_str(), &db) == SQLITE_OK &&
                sqlite3_exec(db, "DROP INDEX paths_index", nullptr, nullptr, nullptr) == SQLITE_OK &&
                sqlite3_close(db) == SQLITE_OK,
            "could not prepare duplicate database");

        auto config = options();
        config.services = MC_SERVICE_INDEXER;
        Context context(config);
        auto primary = context.GetDefaultLocalLibrary();
        const auto paths = primary.IndexerPaths(context);
        require(!paths.empty(), "expected a seeded default library");
        auto extra = Library::OpenLocal(context, directory, LibraryAccess::ReadWrite);
        auto alias = Library::OpenLocal(context, utf8(path / "."), LibraryAccess::ReadWrite);
        require((extra.GetStatus().capabilities & MC_LIBRARY_CAPABILITY_INDEX) && extra.SameLibrary(alias) &&
                !extra.SameLibrary(primary) && context.GetLibrary()->SameLibrary(primary),
            "opening another writer changed the selection or its identity");

        auto reopened = Library::OpenLocal(context, first, LibraryAccess::ReadWrite);
        primary.SelectSources({});
        require(primary.SameLibrary(reopened) && !reopened.GetScope().Get()->sources &&
                context.GetLibrary()->GetScope().Get()->sources,
            "reopening the default writer shared its filter");
        primary.ClearScope();
        context.SetLibrary(extra);
        require(context.GetDefaultLocalLibrary().SameLibrary(primary), "selection changed the default library");
        require(!extra.GetStatus().configured && !context.GetLibraryStatus().configured,
            "selecting an empty library reported configured paths");
        mc_library* rejected = nullptr;
        require(mc_library_open_local(context.Get(), utf8(clone).c_str(), MC_LIBRARY_READ_WRITE, &rejected) ==
                    MC_ERROR_BUSY &&
                !rejected,
            "two files claimed the same library UUID");
        require(sqlite3_open(copy.c_str(), &db) == SQLITE_OK &&
                sqlite3_exec(db, "CREATE INDEX paths_index ON paths(path)", nullptr, nullptr, nullptr) == SQLITE_OK &&
                sqlite3_close(db) == SQLITE_OK,
            "failed open committed schema changes");
        Context other(options());
        require(
            mc_library_open_local(other.Get(), directory.c_str(), MC_LIBRARY_READ_WRITE, &rejected) == MC_ERROR_BUSY &&
                !rejected,
            "another context acquired a live writer");
        auto reader = Library::OpenLocal(context, directory, LibraryAccess::ReadOnly);
        require(reader.GetStatus().capabilities == MC_LIBRARY_CAPABILITY_READ &&
                reader.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_ERROR_UNSUPPORTED,
            "a read-only view gained access to the writer's indexer");
        require(extra.ScheduleScan(other, MC_INDEXER_SCAN_ALL) == MC_ERROR_INVALID_ARGUMENT &&
                extra.AddIndexerPath(other, paths.front()) == MC_ERROR_INVALID_ARGUMENT &&
                extra.IndexerPaths(context).empty(),
            "another context could schedule work or change paths");

        bool leaked = false;
        unsigned started = 0;
        unsigned finished = 0;
        auto unrelated = primary.RegisterIndexerListener(context, [&](const mc_indexer_event&) {
            leaked = true;
        });
        auto listener = extra.RegisterIndexerListener(context, [&](const mc_indexer_event& event) {
            started += event.type == MC_INDEXER_STARTED;
            finished += event.type == MC_INDEXER_FINISHED;
        });
        require(alias.SetIndexerPaths(context, { paths.front(), "" }) == MC_ERROR_INVALID_ARGUMENT &&
                extra.IndexerPaths(context).empty(),
            "invalid path list partially applied");
        require(alias.SetIndexerPaths(context, paths) == MC_OK, "could not add the media directory");
        require(extra.GetStatus().configured && context.GetLibraryStatus().configured && !reader.GetStatus().configured,
            "a path change did not reach the writer and selection, or leaked to a read-only handle");
        context.SetLibrary(primary);

        /* a rebuild cannot merge with the normal scan queued by a path change.
        unchanged edits through another view must not queue extra scans. */
        const auto verifyScans = [&](unsigned expected) {
            unsigned calls = 0;
            mc_result outcome = MC_ERROR_INTERNAL;
            const auto request =
                extra.ScheduleScan(context, MC_INDEXER_REBUILD, [&](mc_result result, std::string_view) {
                    ++calls;
                    outcome = result;
                });
            require(request && context.Wait(request) == MC_OK && calls == 1 && outcome == MC_OK,
                "missing or failed scan completion");
            require(!leaked && started == expected && finished == expected,
                "wrong scan count or event delivered to another library");
            started = finished = 0;
        };
        verifyScans(2);
        bool found = false;
        const auto read =
            extra.OpenTrackSearch(context, TrackSearch {}, [&](mc_result result, TrackList tracks, std::string_view) {
                found = result == MC_OK && tracks.Size() > 0;
            });
        require(context.Wait(read) == MC_OK && found && context.GetLibrary()->SameLibrary(primary) &&
                extra.IndexerPaths(context) == paths,
            "the background library did not index its media");
        require(extra.AddIndexerPath(context, paths.front()) == MC_OK && alias.SetIndexerPaths(context, paths) == MC_OK,
            "reapplying paths failed");
        verifyScans(1);
        context.SetLibrary(extra);
        /* simulate an external edit. the test links its own SQLite copy,
        so keep the live writer's WAL and shared memory in place on close. */
        require(sqlite3_open(utf8(path / "musik.db").c_str(), &db) == SQLITE_OK &&
                sqlite3_db_config(db, SQLITE_DBCONFIG_NO_CKPT_ON_CLOSE, 1, nullptr) == SQLITE_OK &&
                sqlite3_exec(db, "UPDATE paths SET path='external/'", nullptr, nullptr, nullptr) == SQLITE_OK &&
                sqlite3_close(db) == SQLITE_OK,
            "could not simulate a concurrent path edit");
        require(alias.SetIndexerPaths(context, paths) == MC_ERROR_STALE_SNAPSHOT &&
                extra.IndexerPaths(context) == std::vector<std::string> { "external/" },
            "a cached no-op concealed a concurrent path edit");
        require(alias.SetIndexerPaths(context, {}) == MC_OK && extra.IndexerPaths(context).empty() &&
                primary.IndexerPaths(context) == paths,
            "removing paths crossed library boundaries");
        require(!extra.GetStatus().configured && !context.GetLibraryStatus().configured && primary.GetStatus().configured,
            "removing the last path did not clear the selected library's configuration");
        verifyScans(2);

        const auto uuid = extra.GetStatus().uuid;
        require(context.Shutdown() == MC_OK && alias.ScheduleScan(context, MC_INDEXER_SCAN_ALL) == MC_ERROR_BUSY &&
                extra.GetStatus().state == MC_LIBRARY_DISCONNECTED &&
                reader.GetStatus().state == MC_LIBRARY_DISCONNECTED,
            "shutdown left a local view active");
        require(context.GetLibraryStatus().state == MC_LIBRARY_DISCONNECTED,
            "shutdown left the selected local library connected");
        const auto stopped = root / "stopped";
        require(mc_library_open_local(context.Get(), utf8(stopped).c_str(), MC_LIBRARY_READ_WRITE, &rejected) ==
                    MC_ERROR_BUSY &&
                !rejected && !fs::exists(stopped),
            "a stopped context created another database");
        require(Library::OpenLocal(other, directory, LibraryAccess::ReadWrite).GetStatus().uuid == uuid,
            "retained views kept the writer reservation after shutdown");
    }

    void configuredEngine(const char* first, const char* second) {
        bool found = false;
        bool saved = false;
        auto rated = [&](mc_result result, std::string_view) {
            saved = result == MC_OK;
        };

        /* shutting down one context leaves the other writer usable. */
        auto defaults = options();
        defaults.services = MC_SERVICE_LIBRARY;
        Context engine(defaults);
        require(engine.GetDefaultLocalLibrary().GetStatus().configured && engine.GetLibraryStatus().configured,
            "saved paths were ignored without an indexer");
        Context reader(options());
        mc_library* conflict = nullptr;
        require(mc_library_open_local(reader.Get(), first, MC_LIBRARY_READ_WRITE, &conflict) == MC_ERROR_BUSY && !conflict,
            "configured database admitted another writer");
        Context tab(options());
        tab.SetLibrary(Library::OpenLocal(tab, second, LibraryAccess::ReadWrite));
        const auto explicitRead = track(tab).Read(tab, { MC_TRACK_FIELD_RATING },
            [&](mc_result result, TrackPage page, std::string_view) {
                found = result == MC_OK && page.Track(0).Rating() == 3;
            });
        require(tab.Wait(explicitRead) == MC_OK && found, "could not read the second library");
        require(reader.Close() == MC_OK, "reader failed to close");
        mc_context* duplicate = nullptr;
        require(mc_context_create(&defaults, &duplicate, nullptr) == MC_ERROR_BUSY && !duplicate,
            "reader released the default engine reservation");
        require(engine.Close() == MC_OK && tab.Wait(track(tab).SetRating(tab, 4, rated)) == MC_OK && saved,
            "default engine shutdown interrupted another writer");
    }
}

int main(int argc, char** argv) {
    try {
        require(argc == 3, "expected two fixture directories");
        const auto root = fs::u8path(argv[2]).parent_path();
        {
            Context setup(options());
            Library::OpenLocal(setup, utf8(root / "missing-version"), LibraryAccess::ReadWrite);
        }
        rejectDatabase(root / "missing-version",
            "INSERT INTO tracks(id, rating) VALUES(1, 5); DELETE FROM version;",
            "SELECT 1 FROM tracks WHERE rating=5 AND NOT EXISTS (SELECT 1 FROM version)");
        /* the fixture copies one seed. migrate the second copy as an independent v14 library. */
        sqlite3* copy = nullptr;
        require(sqlite3_open(utf8(fs::u8path(argv[2]) / "musik.db").c_str(), &copy) == SQLITE_OK,
            "could not open copied library");
        const auto prepared = sqlite3_exec(copy,
            "DROP TABLE IF EXISTS library_identity; UPDATE version SET version=14;"
            "CREATE TABLE IF NOT EXISTS last_session_play_queue(id INTEGER PRIMARY KEY, track_id INTEGER);"
            "INSERT INTO last_session_play_queue(track_id) VALUES(1);", nullptr, nullptr, nullptr);
        require(sqlite3_close(copy) == SQLITE_OK && prepared == SQLITE_OK, "could not prepare v14 library");
        concurrentOpen(root, argv[1]);
        exercise(argv[1], argv[2]);
        verify(argv[1], 2, "left");
        verify(argv[2], 3, "right");
        configuredEngine(argv[1], argv[2]);
        playbackAcrossTabs(argv[2]);
        mixedSession(argv[2]);
        indexedLibraries(root, argv[1]);
        offlineLibrary(root);
        sharedWriter(root);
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
        replacedDatabase(root);
        unavailableWriter(root);
        redirectedWriter(root, argv[1], argv[2]);
#endif
        return 0;
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
