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
    constexpr ServerId Studio = 1;
    constexpr ServerId Home = 2;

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

    Server MakeServer(ServerId id, const wchar_t* name, UINT port) {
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
        ServerId failed = LocalLibrary;
        int reloads = 0;
        Connections manager(
            context, playback,
            [] {
            },
            [&] {
                ++reloads;
            },
            [&](ServerId id, const std::wstring& error) {
                failed = id;
                failure = error;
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
            manager.Restore();
            bool rejected = false;
            try {
                manager.OpenHost(L"bad\nhost");
            }
            catch (const api::Error& error) {
                rejected = error.Result() == MC_ERROR_INVALID_ARGUMENT;
            }
            Check(rejected && manager.Profiles().empty() && manager.Active() == LocalLibrary,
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
            home.showTab = false;

            manager.Apply({ studio, home });
            Check(manager.Active() == LocalLibrary && manager.Ready() && manager.IsConnecting(Studio),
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
            manager.Apply({ studio, home });
            Check(!manager.IsConnecting(Studio) && reloads == beforeRename, "renaming keeps the session");

            studio.controlPlayback = false;
            manager.Apply({ studio, home });
            Check(playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                "apply a playback change to the active tab without reconnecting");
            CheckQueueEdits(context, playback);

            studio.controlPlayback = true;
            manager.Apply({ studio, home });

            // Replace a pending endpoint before the dispatcher gets its reply.
            // Only the replacement may open the Home tab or report errors.
            home.showTab = true;
            auto replaced = home;
            replaced.websocketPort = firstPort;
            replaced.password = studio.password;
            manager.Apply({ studio, replaced });
            manager.Apply({ studio, home });
            manager.Select(LocalLibrary);
            wait();
            Check(manager.Active() == LocalLibrary, "background completion cannot steal focus");
            Check(playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL, "Local restores local playback");

            const int64_t ids[] { 21, 22 };
            const auto localTracks = context.GetLibrary()->MakeTrackList(ids, std::size(ids));
            Check(playback.InsertResult(localTracks, MC_PLAYBACK_TRACK_APPEND) == MC_OK, "fill the local queue");
            manager.Select(Home);
            const auto shared = playback.Queue();
            Check(shared && shared->Size() == 2, "a streaming tab shares the local queue");
            manager.ToggleServerPlayback(Home);
            Check(FindServer(RemoteLibrarySettings::Read().profiles, Home)->controlPlayback,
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
            manager.Apply({ studio, home });
            Check(manager.Active() == Home && manager.IsConnecting(Home), "replace the selected streaming session");
            wait();
            Check(manager.Active() == Home && manager.Ready(), "the updated stream stays selected");

            manager.Select(Studio);
            Check(manager.Active() == Studio, "reuse the existing session");
            const auto beforeEncoding = reloads;
            manager.ToggleServerPlayback(Home);
            Check(manager.Active() == Studio && reloads == beforeEncoding && manager.IsOpen(Home) &&
                    FindServer(manager.Profiles(), Home)->controlPlayback,
                "the background tab changes mode without switching libraries");
            manager.ToggleServerPlayback(Home);
            ++home.httpPort;
            manager.Apply({ studio, home });
            wait();
            Check(manager.Active() == Studio && reloads == beforeEncoding &&
                    playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
                "editing a background address keeps playback on the selected server");
            home.transcodeMode = MC_REMOTE_TRANSCODE_ORIGINAL;
            manager.Apply({ studio, home });
            Check(manager.IsConnecting(Home), "switch the background stream back to originals");
            wait();
            Check(manager.Active() == Studio && reloads == beforeEncoding &&
                    playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
                "editing background encoding keeps the active library and playback destination");

            home.encoder = MC_REMOTE_TRANSCODER_OPUS;
            home.bitrate = 96;
            manager.Apply({ studio, home });
            Check(!manager.IsConnecting(Home), "inactive encoder preferences do not restart original streaming");

            home.transcodeMode = MC_REMOTE_TRANSCODE_UNRECOGNIZED;
            manager.Apply({ studio, home });
            Check(manager.IsConnecting(Home), "enable conditional transcoding for one connection");
            wait();
            Check(manager.Active() == Studio && reloads == beforeEncoding, "background stream stays in the background");
            const auto beforeMove = reloads;
            manager.Move(Home, Studio);
            Check(manager.Active() == Studio && manager.Ready() && reloads == beforeMove && manager.IsOpen(Home) &&
                    manager.TabOrder() == std::vector<ServerId> { LocalLibrary, Home, Studio },
                "dragging a background tab preserves both sessions and selection");
            manager.Move(LocalLibrary, Studio);
            Check(manager.TabOrder() == std::vector<ServerId> { Home, Studio, LocalLibrary } &&
                    manager.Profiles().front().id == Studio,
                "Local can move without rearranging the editor");
        }
        else if (mode == L"disconnected") {
            manager.Restore();
            Check(manager.Profiles().size() == 2 && !manager.IsOpen(Home) && !manager.IsOpen(Studio),
                "restore disconnected profiles without opening sessions");
            Check(manager.Active() == LocalLibrary && manager.TabOrder() == std::vector<ServerId> { LocalLibrary },
                "closed tabs stay unchecked after restart");
            auto updated = manager.Profiles();
            for (auto& profile : updated) {
                profile.showTab = true;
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

            Check(manager.Active() == Studio && manager.IsOpen(Studio) && manager.Profiles().size() == 2,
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

            Check(manager.Active() == Studio && !manager.Ready() && manager.Profiles().size() == 2,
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
            const auto& home = manager.Profiles().back();
            Check(home.transcodeMode == MC_REMOTE_TRANSCODE_UNRECOGNIZED && home.encoder == MC_REMOTE_TRANSCODER_OPUS &&
                    home.bitrate == 96 && manager.Profiles().front().transcodeMode == MC_REMOTE_TRANSCODE_ORIGINAL,
                "restore independent streaming settings after restart");
            Check(manager.TabOrder() == std::vector<ServerId> { Home, Studio, LocalLibrary } &&
                    manager.Profiles().front().name == "Office",
                "restore tab order and the edited title");
            if (mode == L"local") {
                manager.Move(Home, Studio);
            }

            if (mode == L"remote") {
                Check(manager.Active() == Studio, "restore selected server");
                manager.Select(LocalLibrary);
            }
            else {
                Check(manager.Active() == LocalLibrary, "restore Local with two open tabs");
                auto edited = manager.Profiles();
                edited.back().password.clear();
                manager.Apply(edited);
                while (manager.IsConnecting(Home)) {
                    Check(context.WaitAndDispatch() == MC_OK, "dispatch rejected connection");
                }

                Check(failed == Home && !manager.IsOpen(Home) && manager.Active() == LocalLibrary && manager.Ready() &&
                        manager.TabOrder().size() == 3,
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
                edited.back().password = "fixture-" + std::to_string(secondPort);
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
                edited.back().showTab = false;
                manager.Apply(edited);
                Check(manager.Active() == LocalLibrary && !manager.IsOpen(Home) && manager.IsOpen(Studio),
                    "unchecking a server disconnects only that session");
                while (playback.Queue()->SameEntries(*online)) {
                    Check(context.WaitAndDispatch() == MC_OK, "wait for the queue to report the disconnect");
                }
                const auto offline = playback.Queue();
                Check(offline->Size() == 1 && queued.GetStatus().state != MC_LIBRARY_CONNECTED &&
                        manager.ServerTitle(queued) == L"Home",
                    "keep the disconnected row and its server name");

                // Cancel a pending reconnect and reopen before it can deliver
                // its old completion. Neither cancellation should report a failure.
                edited.back().showTab = true;
                manager.Apply(edited);
                manager.Close(Home);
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
                Check(origin && manager.ServerTitle(*origin) == L"Office", "label a visible source");
                manager.Select(LocalLibrary);
                manager.Disconnect(Studio);
                manager.Apply(manager.Profiles());
                Check(manager.ServerTitle(*origin) == L"Office" && manager.TabOrder().size() == 3 &&
                        !manager.IsOpen(Studio) && playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                    "disconnecting keeps the tab but releases remote playback");
                manager.Reconnect(Studio);
                wait();
                Check(manager.Active() == LocalLibrary && manager.IsOpen(Studio), "background reconnect keeps focus");
                manager.Select(Studio);
                manager.Disconnect(Studio);
                Check(manager.Active() == Studio && !manager.Ready() && !manager.PlaybackForTab(),
                    "the disconnected server tab cannot control local playback");
                manager.Select(LocalLibrary);
                manager.Select(Studio);
                Check(!manager.Ready() && !manager.IsConnecting(Studio),
                    "selecting a disconnected tab leaves it offline");
                manager.Reconnect(Studio);
                wait();
                Check(manager.Ready() && manager.Active() == Studio && origin->SameLibrary(*context.GetLibrary()) &&
                        manager.PlaybackForTab() && playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
                    "reconnect restores the selected library");
                manager.Select(LocalLibrary);
                manager.Close(Studio);
                Check(!manager.IsOpen(Studio) && manager.IsOpen(Home) && manager.TabOrder().size() == 2 &&
                        playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                    "closing a background tab disconnects only that server");
                manager.Select(Home);
                manager.Close(Home);
                Check(manager.Active() == LocalLibrary && manager.Ready() && manager.TabOrder().size() == 1 &&
                        queued.GetStatus().state != MC_LIBRARY_CONNECTED,
                    "closing the selected tab disconnects it and returns to Local");
                const auto saved = RemoteLibrarySettings::Read();
                Check(saved.profiles.size() == 2 && !saved.profiles[0].showTab && !saved.profiles[1].showTab,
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
        options.flags = MC_CONTEXT_START_LOCAL;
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
