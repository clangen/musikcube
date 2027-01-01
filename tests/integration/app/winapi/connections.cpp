#include "app/library/connections.h"
#include "shared/queue-removal.h"
#include "shared/text/encoding.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <thread>

namespace {
    namespace api = musik::core::api;
    constexpr LibraryId Studio = 2;
    constexpr LibraryId Home = 3;

    void Check(bool condition, const char* description) {
        if (!condition) {
            throw std::runtime_error(description);
        }
    }

    void Serve(api::Context& context) {
        bool done = false;
        std::thread input([&] {
            getchar();
            Check(context.PostAsync([&] {
                done = true;
            }) == MC_OK,
                "stop test server");
        });

        puts("ready");
        fflush(stdout);
        while (!done) {
            Check(context.WaitAndDispatch() == MC_OK, "dispatch test server");
        }

        input.join();
    }

    Server MakeServer(LibraryId id, const wchar_t* name, UINT port) {
        Server profile;
        profile.id = id;
        profile.name = wtl::Utf8(name);
        profile.host = "127.0.0.1";
        profile.websocketPort = port;
        profile.password = "fixture-" + std::to_string(port);
        return profile;
    }

    api::PlayQueue WaitForQueue(api::Context& context, api::Playback& playback, size_t size) {
        for (;;) {
            auto queue = playback.Queue();
            if (queue && queue->Size() == size) {
                return std::move(*queue);
            }
            Check(context.WaitAndDispatch() == MC_OK, "wait for the queue revision");
        }
    }

    void CheckQueueEdits(api::Context& context, api::Playback& playback) {
        WaitForQueue(context, playback, 0);
        const int64_t ids[] { 10, 11, 10, 12, 13, 14 };
        const auto tracks = context.GetLibrary()->MakeTrackList(ids, std::size(ids));
        Check(playback.InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND) == MC_OK, "append a block to Now Playing");
        auto before = WaitForQueue(context, playback, std::size(ids));

        QueueRemoval removal;
        Check(removal.Start(playback, before, { 1, 1 }) == MC_ERROR_INVALID_ARGUMENT, "reject repeated positions");
        // A sorted view can map selected rows to nonadjacent positions in any order.
        Check(removal.Start(playback, before, { 4, 1, 2 }) == MC_OK, "remove selected queue occurrences");
        while (removal.Pending()) {
            Check(context.WaitAndDispatch() == MC_OK && removal.Continue(playback) == MC_OK, "advance queue edits");
        }
        auto after = WaitForQueue(context, playback, 3);
        const auto kept = after.Tracks();
        Check(kept.Id(0) == 10 && kept.Id(1) == 12 && kept.Id(2) == 14, "keep the first duplicate and original order");
        Check(removal.Start(playback, before, { 0 }) == MC_ERROR_STALE_SNAPSHOT, "reject an outdated queue selection");
        if (playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL) {
            Check(removal.Start(playback, after, { 0, 1, 2 }) == MC_OK, "delete all selected local rows");
        }
        else {
            Check(playback.ClearQueue() == MC_OK, "clear Now Playing");
        }
        WaitForQueue(context, playback, 0);
    }

    void Exercise(api::Context& context, std::wstring_view mode, UINT firstPort, UINT secondPort) {
        auto playback = context.GetPlayback();
        std::wstring failure;
        LibraryId failed = DefaultLocalLibrary;
        int reloads = 0;
        std::optional<LibraryId> watched;
        bool started = false, finished = false;
        Connections manager(
            context, playback,
            [] {
            },
            [&] {
                ++reloads;
            },
            [&](LibraryId id, const std::wstring& error) {
                failed = id;
                failure = error;
            },
            [&](LibraryId id, const mc_indexer_event& event) {
                if (id == watched) {
                    started |= event.type == MC_INDEXER_STARTED;
                    finished |= event.type == MC_INDEXER_FINISHED;
                }
            });

        auto wait = [&] {
            while (manager.IsConnecting(Studio) || manager.IsConnecting(Home)) {
                Check(context.WaitAndDispatch() == MC_OK, "dispatch connection");
            }

            if (!failure.empty()) {
                fwprintf(stderr, L"Connection error: %ls\n", failure.c_str());
                throw std::runtime_error("connection failed");
            }
        };

        if (mode == L"setup") {
            auto original = LibrarySettings::Read();
            auto named = original.NewLocal("Archive");
            auto archive = named.Open(context);
            named.options.scan_on_startup = false;
            original.defaultLocal.scan_on_startup = false;
            original.defaultLocal.remove_missing_files = false;
            original.locals.push_back(named);
            original.SetOpen(named.id, true);
            original.SetOpen(DefaultLocalLibrary, false);
            original.selected = named.id;
            Check(original.Save() == MC_OK, "save a named library without a default tab");

            manager.Restore();
            Check(manager.Active() == named.id && manager.Ready() && archive.SameLibrary(*context.GetLibrary()) &&
                    manager.LibraryTitle(archive) == L"Archive",
                "restore a named local library by identity");
            manager.Select(DefaultLocalLibrary);
            Check(context.GetDefaultLocalLibrary().SameLibrary(*context.GetLibrary()), "reopen the default local tab");
            bool rejected = false;
            try {
                manager.OpenHost(L"bad\nhost");
            }
            catch (const api::Error& error) {
                rejected = error.Result() == MC_ERROR_INVALID_ARGUMENT;
            }
            Check(rejected && manager.Settings().remotes.empty() && manager.Active() == DefaultLocalLibrary,
                "failed host requests leave the saved profiles intact");
            auto studio = MakeServer(Studio, L"Studio", firstPort);
            studio.controlPlayback = true;
            auto home = MakeServer(Home, L"studio", secondPort);
            Check(!ValidateServers({ studio, home }).empty(), "reject duplicate names");
            home.name = "Home";
            const auto validPort = home.websocketPort;
            home.websocketPort = UINT16_MAX + 1;
            Check(!ValidateServers({ studio, home }).empty(), "reject ports outside the wire format");
            home.websocketPort = validPort;
            home.bitrate = 0;
            Check(!ValidateServers({ studio, home }).empty(), "reject bitrates the editor cannot restore");
            home.bitrate = 128;
            auto apply = [&](const Server& second, bool open) {
                auto draft = manager.Settings();
                draft.remotes = { studio, second };
                draft.SetOpen(Studio, true);
                draft.SetOpen(Home, open);
                manager.Apply(std::move(draft));
            };

            apply(home, false);
            Check(manager.Active() == DefaultLocalLibrary && manager.Ready() && manager.IsConnecting(Studio),
                "opening from the manager leaves the current library available");
            wait();
            Check(manager.Ready(), "enable the selected library on success");
            const auto beforeRename = reloads;
            Check(manager.Active() == Studio && !manager.IsOpen(Home), "only checked profiles open");
            // The sidebar can load all playlist names without clearing the current source filter.
            auto browsing = context.GetLibrary();
            browsing->SelectSources({ 0 });
            auto unfiltered = manager.OpenRemoteLibrary();
            Check(browsing->SameLibrary(unfiltered) && !unfiltered.GetScope().Get()->sources &&
                    browsing->GetScope().Get()->sources,
                "sidebar and browsing share the server but have independent filters");
            std::optional<mc_result> listed;
            unfiltered.ListPlaylists(context, [&](mc_result result, std::vector<api::PlaylistEntry>, std::string_view) {
                listed = result;
            });
            browsing->ClearScope();
            while (!listed) {
                Check(context.WaitAndDispatch() == MC_OK, "dispatch playlist listing");
            }
            Check(*listed == MC_OK, "source changes leave the unfiltered playlist request intact");
            Check(playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE, "control the first server");
            CheckQueueEdits(context, playback);

            studio.name = "Office";
            apply(home, false);
            Check(!manager.IsConnecting(Studio) && reloads == beforeRename, "renaming keeps the session");

            studio.controlPlayback = false;
            apply(home, false);
            Check(playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                "apply a playback change to the active tab without reconnecting");
            CheckQueueEdits(context, playback);

            studio.controlPlayback = true;
            apply(home, false);

            // Replace a pending endpoint before the dispatcher gets its reply.
            // Only the replacement may open the Home tab or report errors.
            auto replaced = home;
            replaced.websocketPort = firstPort;
            replaced.password = studio.password;
            apply(replaced, true);
            apply(home, true);
            manager.Select(DefaultLocalLibrary);
            wait();
            Check(manager.Active() == DefaultLocalLibrary, "background completion cannot steal focus");
            Check(playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL, "Local restores local playback");

            const int64_t ids[] { 21, 22 };
            const auto localTracks = context.GetLibrary()->MakeTrackList(ids, std::size(ids));
            Check(playback.InsertResult(localTracks, MC_PLAYBACK_TRACK_APPEND) == MC_OK, "fill the local queue");
            manager.Select(Home);
            const auto shared = playback.Queue();
            Check(shared && shared->Size() == 2, "a streaming tab shares the local queue");
            manager.ToggleServerPlayback(Home);
            Check(FindServer(LibrarySettings::Read().remotes, Home)->controlPlayback,
                "the tab action saves the server playback preference");
            WaitForQueue(context, playback, 0);
            const auto track = context.GetLibrary()->MakeTrackList(ids, 1);
            Check(playback.InsertResult(track, MC_PLAYBACK_TRACK_APPEND) == MC_OK, "queue on Home");
            WaitForQueue(context, playback, 1);
            auto* controls = manager.PlaybackForTab();
            Check(controls && controls->Control(MC_PLAYBACK_TOGGLE_MUTE) == MC_OK, "mute Home");
            while (!playback.State()->muted) {
                Check(context.WaitAndDispatch() == MC_OK, "wait for Home to confirm mute");
            }
            manager.Select(Studio);
            WaitForQueue(context, playback, 0);
            Check(!playback.State()->muted, "Studio has independent controls");
            manager.Select(Home);
            WaitForQueue(context, playback, 1);
            Check(playback.State()->muted, "return to Home's controls");
            Check(playback.ClearQueue() == MC_OK, "clear Home");
            WaitForQueue(context, playback, 0);
            manager.ToggleServerPlayback(Home);
            const auto restored = playback.Queue();
            Check(restored && restored->Size() == 2, "streaming restores the local queue");
            Check(!playback.State()->muted, "Home does not mute local playback");
            Check(playback.ClearQueue() == MC_OK, "clear local playback");
            Check(manager.Active() == Home && playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                "switch to Home with local playback");
            home.transcodeMode = MC_REMOTE_TRANSCODE_ALWAYS;
            home.encoder = MC_REMOTE_TRANSCODER_FLAC;
            apply(home, true);
            Check(manager.Active() == Home && manager.IsConnecting(Home), "replace the selected streaming session");
            wait();
            Check(manager.Active() == Home && manager.Ready(), "the updated stream stays selected");

            manager.Select(Studio);
            Check(manager.Active() == Studio, "reuse the existing session");
            const auto beforeEncoding = reloads;
            manager.ToggleServerPlayback(Home);
            Check(manager.Active() == Studio && reloads == beforeEncoding && manager.IsOpen(Home) &&
                    FindServer(manager.Settings().remotes, Home)->controlPlayback,
                "the background tab changes mode without switching libraries");
            manager.ToggleServerPlayback(Home);
            ++home.httpPort;
            apply(home, true);
            wait();
            Check(manager.Active() == Studio && reloads == beforeEncoding &&
                    playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
                "editing a background address keeps playback on the selected server");
            home.transcodeMode = MC_REMOTE_TRANSCODE_ORIGINAL;
            apply(home, true);
            Check(manager.IsConnecting(Home), "switch the background stream back to originals");
            wait();
            Check(manager.Active() == Studio && reloads == beforeEncoding &&
                    playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
                "editing background encoding keeps the active library and playback destination");

            home.encoder = MC_REMOTE_TRANSCODER_OPUS;
            home.bitrate = 96;
            apply(home, true);
            Check(!manager.IsConnecting(Home), "inactive encoder preferences do not restart original streaming");

            home.transcodeMode = MC_REMOTE_TRANSCODE_UNRECOGNIZED;
            apply(home, true);
            Check(manager.IsConnecting(Home), "enable conditional transcoding for one connection");
            wait();
            Check(manager.Active() == Studio && reloads == beforeEncoding, "background stream stays in the background");
            const auto beforeMove = reloads;
            manager.Move(Home, named.id);
            const auto mixed = LibrarySettings::Read();
            Check(mixed.order == std::vector<LibraryId> { Home, named.id, DefaultLocalLibrary, Studio } &&
                    !mixed.defaultLocal.scan_on_startup && !mixed.defaultLocal.remove_missing_files &&
                    !mixed.locals.at(0).options.scan_on_startup && mixed.locals.at(0).options.remove_missing_files,
                "editing and moving servers preserves local tabs and independent scan settings");
            manager.Move(DefaultLocalLibrary, Home);
            manager.Close(named.id);
            Check(LibrarySettings::Read().locals.size() == 1, "closing a named tab keeps its saved library");
            Check(manager.Active() == Studio && manager.Ready() && reloads == beforeMove && manager.IsOpen(Home) &&
                    manager.Settings().order == std::vector<LibraryId> { DefaultLocalLibrary, Home, Studio },
                "dragging a background tab preserves both sessions and selection");
            manager.Move(DefaultLocalLibrary, Studio);
            Check(manager.Settings().order == std::vector<LibraryId> { Home, Studio, DefaultLocalLibrary } &&
                    manager.Settings().remotes.front().id == Studio,
                "Local can move without rearranging the editor");

            auto locals = manager.Settings();
            auto fresh = locals.NewLocal("Live");
            fresh.options.remove_missing_files = false;
            locals.locals.push_back(fresh);
            locals.SetOpen(fresh.id, true);
            locals.SetOpen(DefaultLocalLibrary, false);
            manager.ApplyLocalLibraries(locals);
            Check(manager.IsOpen(fresh.id) && manager.Active() == Studio && reloads == beforeMove &&
                    playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
                "opening a local tab preserves the selected server and playback");
            const auto directory = std::filesystem::u8path(fresh.directory);
            const auto music = directory / "Music";
            std::filesystem::create_directory(music);
            watched = fresh.id;
            Check(manager.SetLocalFolders(fresh.id, { music.u8string() }) == MC_OK &&
                    manager.LocalFolders(fresh.id).size() == 1 && manager.LocalFolders(named.id).empty(),
                "save music folders only for the edited library");

            /* a source scan and a path scan can arrive in the same dispatch. */
            while (!finished || manager.ScanUpdates(fresh.id)) {
                Check(context.WaitAndDispatch() == MC_OK, "dispatch background scan");
            }
            Check(started && manager.Active() == Studio && !manager.ScanUpdates(Studio),
                "a background scan starts and clears on its own local tab");

            manager.Select(fresh.id);
            const auto live = context.GetLibrary();
            locals = manager.Settings();
            auto stale = locals;
            locals.locals.back().name = "Concerts";
            locals.locals.back().options.scan_on_startup = false;
            manager.ApplyLocalLibraries(locals);
            const auto saved = LibrarySettings::Read();
            Check(manager.LibraryTitle(*live) == L"Concerts" && !saved.locals.back().options.scan_on_startup &&
                    !saved.locals.back().options.remove_missing_files && saved.selected == fresh.id,
                "renaming updates queue labels and keeps independent scan preferences");

            stale.SetOpen(fresh.id, false);
            rejected = false;
            try {
                manager.ApplyLocalLibraries(stale);
            }
            catch (const api::Error& error) {
                rejected = error.Result() == MC_ERROR_STALE_SNAPSHOT;
            }
            Check(rejected && manager.Active() == fresh.id && manager.LibraryTitle(*live) == L"Concerts" &&
                    LibrarySettings::Read().IsOpen(fresh.id),
                "a stale editor cannot revert a rename or close a live tab");

            auto invalid = manager.Settings();
            auto missing = invalid.NewLocal("Missing");
            missing.access = api::LibraryAccess::ReadWriteExisting;
            invalid.locals.push_back(missing);
            invalid.SetOpen(missing.id, true);
            rejected = false;
            try {
                manager.ApplyLocalLibraries(invalid);
            }
            catch (const api::Error&) {
                rejected = true;
            }
            Check(rejected && !manager.Settings().IsLocal(missing.id) && !LibrarySettings::Read().IsOpen(missing.id) &&
                    manager.Active() == fresh.id && live->SameLibrary(*context.GetLibrary()),
                "a failed open leaves the active view and saved tabs unchanged");

            locals.SetOpen(DefaultLocalLibrary, true);
            locals.SetOpen(fresh.id, false);
            locals.locals.pop_back();
            manager.ApplyLocalLibraries(locals);
            Check(manager.Active() == DefaultLocalLibrary && !manager.Settings().IsLocal(fresh.id) &&
                    std::filesystem::is_regular_file(directory / "musik.db") && manager.LibraryTitle(*live).empty(),
                "forgetting the selected library falls back to Local without deleting its database");

            const auto imported = locals.ExistingLocal("Reopened", fresh.directory);
            locals.locals.push_back(imported);
            locals.SetOpen(imported.id, true);
            manager.ApplyLocalLibraries(locals);
            Check(manager.LocalFolders(imported.id).size() == 1 && manager.LibraryTitle(*live) == L"Reopened",
                "open an existing library in place with its original folders");
            manager.Close(imported.id);
            manager.Select(Studio);
        }
        else if (mode == L"disconnected") {
            /* a removable drive can be absent while its tab is still saved. */
            auto offline = LibrarySettings::Read();
            auto missing = offline.NewLocal("Offline");
            offline.locals.push_back(missing);
            offline.SetOpen(missing.id, true);
            Check(offline.Save() == MC_OK, "save a tab on an unavailable drive");
            manager.Restore();
            Check(failed == missing.id && !failure.empty(), "report the unavailable library on restore");
            failure.clear();
            bool rejected = false;
            try {
                manager.Close(DefaultLocalLibrary);
            }
            catch (const api::Error&) {
                rejected = true;
            }
            Check(rejected && manager.Active() == DefaultLocalLibrary && manager.Ready() &&
                    LibrarySettings::Read().IsOpen(DefaultLocalLibrary),
                "an unavailable fallback must leave the selected tab visible and saved");
            manager.Close(missing.id);
            Check(manager.Settings().remotes.size() == 2 && !manager.IsOpen(Home) && !manager.IsOpen(Studio),
                "restore disconnected profiles without opening sessions");
            Check(manager.Active() == DefaultLocalLibrary &&
                    manager.Settings().order == std::vector<LibraryId> { DefaultLocalLibrary },
                "closed tabs stay unchecked after restart");
            auto updated = manager.Settings();
            for (const auto& server : updated.remotes) {
                updated.SetOpen(server.id, true);
            }
            manager.Apply(updated);
            manager.Select(Home);
            Check(manager.Active() == Home && !manager.Ready() && manager.IsConnecting(Home),
                "clicking selects a server before its reply");
            manager.Move(Home, Studio);
            wait();
            Check(manager.Active() == Home && manager.Ready(), "pending connection survives a reorder");
            manager.Select(Studio);
            wait();

            // The test driver stops Home while Studio is selected.
            const auto beforeRecovery = reloads;
            puts("restart home");
            fflush(stdout);
            while (manager.IsOpen(Home)) {
                Check(context.WaitAndDispatch() == MC_OK, "dispatch lost connection");
            }

            Check(manager.Active() == Studio && manager.IsOpen(Studio) && manager.Settings().remotes.size() == 2,
                "a dropped background session leaves its profile and active neighbor intact");

            while (!manager.IsOpen(Home)) {
                Check(context.WaitAndDispatch() == MC_OK, "dispatch background recovery");
            }
            Check(manager.Active() == Studio && reloads == beforeRecovery, "background recovery preserves focus");

            puts("restart studio");
            fflush(stdout);
            while (manager.IsOpen(Studio)) {
                Check(context.WaitAndDispatch() == MC_OK, "dispatch lost active connection");
            }

            Check(manager.Active() == Studio && !manager.Ready() && manager.Settings().remotes.size() == 2,
                "a dropped active session leaves its tab selected and offline");
            while (!manager.Ready()) {
                Check(context.WaitAndDispatch() == MC_OK, "dispatch selected tab recovery");
            }
            Check(manager.Active() == Studio && manager.IsOpen(Home) && context.GetLibrary().has_value() &&
                    reloads > beforeRecovery,
                "the selected library recovers automatically");
        }
        else {
            if (mode == L"remote") {
                manager.Restore(L"bad\nhost");
                Check(!failure.empty(), "report the rejected startup host");
                failure.clear();
            }
            else {
                manager.Restore();
            }
            wait();
            Check(manager.IsOpen(Studio) && manager.IsOpen(Home), "restore both sessions");
            const auto& home = manager.Settings().remotes.back();
            Check(home.transcodeMode == MC_REMOTE_TRANSCODE_UNRECOGNIZED && home.encoder == MC_REMOTE_TRANSCODER_OPUS &&
                    home.bitrate == 96 &&
                    manager.Settings().remotes.front().transcodeMode == MC_REMOTE_TRANSCODE_ORIGINAL,
                "restore independent streaming settings after restart");
            Check(manager.Settings().order == std::vector<LibraryId> { Home, Studio, DefaultLocalLibrary } &&
                    manager.Settings().remotes.front().name == "Office",
                "restore tab order and the edited title");
            if (mode == L"local") {
                manager.Move(Home, Studio);
            }

            if (mode == L"remote") {
                Check(manager.Active() == Studio, "restore selected server");
                manager.Select(DefaultLocalLibrary);
            }
            else {
                Check(manager.Active() == DefaultLocalLibrary, "restore Local with two open tabs");
                auto edited = manager.Settings();
                edited.remotes.back().password.clear();
                manager.Apply(edited);
                while (manager.IsConnecting(Home)) {
                    Check(context.WaitAndDispatch() == MC_OK, "dispatch rejected connection");
                }

                Check(failed == Home && !manager.IsOpen(Home) && manager.Active() == DefaultLocalLibrary &&
                        manager.Ready() && manager.Settings().order.size() == 3,
                    "failed manager connection stays visible without taking focus");
                failure.clear();

                manager.Select(Studio);
                manager.Select(Home);
                Check(playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                    "streaming uses local playback while connecting");
                Check(manager.Active() == Home && !manager.Ready() && manager.PlaybackForTab() == &playback,
                    "a streaming tab can still control local playback while connecting");
                while (manager.IsConnecting(Home)) {
                    Check(context.WaitAndDispatch() == MC_OK, "dispatch failed retry");
                }
                Check(failure.find(L"password") != std::wstring::npos && manager.Active() == Home && !manager.Ready(),
                    "a rejected retry identifies the password and keeps the selected tab");
                Check(playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                    "streaming uses local playback after a failed retry");

                failure.clear();
                edited = manager.Settings();
                edited.remotes.back().password = "fixture-" + std::to_string(secondPort);
                manager.Apply(edited);
                wait();
                Check(manager.Active() == Home, "retry the corrected connection");

                // The local queue owns this reference even while Home has no tab.
                const int64_t id = 42;
                const auto tracks = context.GetLibrary()->MakeTrackList(&id, 1);
                Check(playback.InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND) == MC_OK, "queue a remote track");
                const auto online = playback.Queue();
                Check(online && online->Size() == 1, "show the remote row in Now Playing");
                const auto queued = online->Tracks().Ref(0).GetLibrary();
                edited = manager.Settings();
                edited.SetOpen(Home, false);
                manager.Apply(edited);
                Check(manager.Active() == DefaultLocalLibrary && !manager.IsOpen(Home) && manager.IsOpen(Studio),
                    "unchecking a server disconnects only that session");
                while (playback.Queue()->SameEntries(*online)) {
                    Check(context.WaitAndDispatch() == MC_OK, "wait for the queue to report the disconnect");
                }
                const auto offline = playback.Queue();
                Check(offline->Size() == 1 && queued.GetStatus().state != MC_LIBRARY_CONNECTED &&
                        manager.LibraryTitle(queued) == L"Home",
                    "keep the disconnected row and its server name");

                // Cancel a pending reconnect and reopen before it can deliver
                // its old completion. Neither cancellation should report a failure.
                edited = manager.Settings();
                edited.SetOpen(Home, true);
                manager.Apply(edited);
                manager.Close(Home);
                edited = manager.Settings();
                edited.SetOpen(Home, true);
                manager.Apply(edited);
                wait();
                while (playback.Queue()->SameEntries(*offline)) {
                    Check(context.WaitAndDispatch() == MC_OK, "wait for the existing queue row to reconnect");
                }
                Check(queued.GetStatus().state == MC_LIBRARY_CONNECTED && queued.SameLibrary(*context.GetLibrary()),
                    "rechecking the server restores the original queue entry");
                Check(playback.ClearQueue() == MC_OK, "clear the restored queue");

                manager.Select(Studio);
                auto origin = context.GetLibrary();
                Check(origin && manager.LibraryTitle(*origin) == L"Office", "label a visible source");
                manager.Select(DefaultLocalLibrary);
                manager.Disconnect(Studio);
                manager.Apply(manager.Settings());
                Check(manager.LibraryTitle(*origin) == L"Office" && manager.Settings().order.size() == 3 &&
                        !manager.IsOpen(Studio) && playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                    "disconnecting keeps the tab but releases remote playback");
                manager.Reconnect(Studio);
                wait();
                Check(manager.Active() == DefaultLocalLibrary && manager.IsOpen(Studio),
                    "background reconnect keeps focus");
                manager.Select(Studio);
                manager.Disconnect(Studio);
                Check(manager.Active() == Studio && !manager.Ready() && !manager.PlaybackForTab(),
                    "the disconnected server tab cannot control local playback");
                manager.Select(DefaultLocalLibrary);
                manager.Select(Studio);
                Check(!manager.Ready() && !manager.IsConnecting(Studio) &&
                        context.GetLibrary()->SameLibrary(context.GetDefaultLocalLibrary()),
                    "selecting a disconnected tab leaves it offline");
                manager.Reconnect(Studio);
                wait();
                Check(manager.Ready() && manager.Active() == Studio && origin->SameLibrary(*context.GetLibrary()) &&
                        manager.PlaybackForTab() && playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
                    "reconnect restores the selected library");
                manager.Select(DefaultLocalLibrary);
                manager.Close(Studio);
                Check(!manager.IsOpen(Studio) && manager.IsOpen(Home) && manager.Settings().order.size() == 2 &&
                        playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                    "closing a background tab disconnects only that server");
                manager.Select(Home);
                manager.Close(Home);
                Check(manager.Active() == DefaultLocalLibrary && manager.Ready() &&
                        manager.Settings().order.size() == 1 && queued.GetStatus().state != MC_LIBRARY_CONNECTED,
                    "closing the selected tab disconnects it and returns to Local");
                const auto saved = LibrarySettings::Read();
                Check(saved.remotes.size() == 2 && !saved.IsOpen(Studio) && !saved.IsOpen(Home),
                    "closed servers remain saved and unchecked");
            }
        }

        manager.Shutdown();
        Check(!manager.IsOpen(Studio) && !manager.IsOpen(Home), "release all sessions");
    }
}

int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 3 || argc == 5, "expected mode, plugin directory and optional server ports");
        Check(GetEnvironmentVariableW(L"WTL_CONNECTION_TEST", nullptr, 0) != 0,
            "run via connections.js to use an isolated profile");
        const auto plugins = std::filesystem::path(argv[2]).u8string();
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        options.plugin_directory = plugins.c_str();
        api::Context context(options);
        if (argc == 3) {
            Serve(context);
        }
        else {
            Exercise(context, argv[1], _wtoi(argv[3]), _wtoi(argv[4]));
        }

        return 0;
    }
    catch (const std::exception& error) {
        fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
