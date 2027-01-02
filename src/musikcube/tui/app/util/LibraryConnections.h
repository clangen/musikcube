#pragma once

/* `MainLayout` owns one `LibraryConnections` for the TUI. it manages saved
local and remote libraries, selects the library to browse in the shared core context,
and routes playback to the local machine or the selected server.

use `Locals()` and `Remotes()` to edit saved libraries. `TabOrder()` lists the
libraries that open at startup. */

#include "LayoutSettings.h"
#include <shared/LibrarySettings.h>
#include <musikcore/context.hpp>
#include <musikcore/library.hpp>
#include <musikcore/settings.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace musik { namespace cube {
    class LibraryConnections {
    public:
        using MusicPaths = std::map<LibraryId, std::vector<std::string>>;

        struct LocalSaveResult {
            mc_result status;
            /* the library settings have committed if a path update failed. */
            std::optional<LibraryId> failedPaths;
        };

        /* the caller owns the core context and must keep it alive for the lifetime of this object.
        in the change callback, `MainLayout` closes the current `LibraryLayout` if
        `libraryChanged` is true and otherwise refreshes the UI in place. */
        LibraryConnections(core::api::Context& context, std::function<void(bool libraryChanged)> changed,
            std::function<void(LibraryId, const mc_indexer_event&)> indexed = {});

        ~LibraryConnections();

        /* connect visible tabs and restore the last selection at startup. */
        mc_result Restore();

        /* update `Active()` even if saving the selection fails. even after
        `MC_OK`, check `Ready()` before querying the library and check again in the
        change callback if the server is still connecting. */
        mc_result Select(LibraryId id);

        /* swap two visible tab positions without switching libraries. */
        mc_result SwapTabs(size_t first, size_t second);

        /* stop the remote connection and automatic retries. keep the remote and
        session so queued tracks can recover when the user reconnects. */
        mc_result Disconnect(LibraryId id);

        /* try the selected library again unless it is already ready or connecting. */
        mc_result Retry();

        /* remove a saved remote library. switch to the
        next visible library if the removed library was selected. */
        mc_result Remove(LibraryId id);

        /* return true if saving this remote would switch or reopen the active library.
        ask about unsaved playlist edits before applying such a change. */
        bool WouldReopenLibrary(const SavedRemoteLibrary& remote, bool visible = true) const;

        /* add a remote library when its id is `DefaultLocalLibrary`, or update the matching remote.
        connect visible remotes when added, replaced or rechecked. hiding the
        selected tab switches to the next available library. */
        mc_result Save(SavedRemoteLibrary remote, bool visible = true);

        LibrarySettings EditLibraries() const { return *this->settings; }
        /* the settings file and each database commit separately. keep the
        updated draft on a path error so the caller can retry the edit. */
        LocalSaveResult SaveLocalLibraries(LibrarySettings& draft, const MusicPaths& paths);
        std::vector<std::string> LocalPaths(LibraryId id);

        /* release local views, remote sessions and listeners before shutting down the core context. */
        void Shutdown();

        /* the editors also show hidden libraries. */
        const std::vector<LibraryId>& TabOrder() const { return this->settings->order; }
        const std::vector<SavedRemoteLibrary>& Remotes() const { return this->settings->remotes; }
        const std::vector<SavedLocalLibrary>& Locals() const { return this->settings->locals; }

        const SavedLocalLibrary* FindLocal(LibraryId id) const;
        bool IsLocal(LibraryId id) const { return this->settings->IsLocal(id); }
        bool TabVisible(LibraryId id) const { return this->settings->IsOpen(id); }
        bool IsIndexing(LibraryId id) const;
        bool HasMultipleTabs() const;
        bool NeedsDefaultLibrarySetup() const { return this->settings->NeedsDefaultLibrarySetup(this->context); }

        /* return the selected library id or `DefaultLocalLibrary`, even while the selection is offline. */
        LibraryId Active() const { return this->active; }

        /* use this to decide whether to offer `Disconnect()` for a remote library.
        a session stays open while connecting or waiting to retry. */
        bool IsOpen(LibraryId id) const;

        /* check whether a remote session is connected without starting a login.
        the local library is always available without a remote session. */
        bool IsConnected(LibraryId id) const;

        /* while this returns false, queries against the context could still reach
        the previous library. `MainLayout::IsLibraryConnected()` checks both `Ready()`
        and the core connection state before creating a `LibraryLayout`. */
        bool Ready() const;

        /* for a remote library, show connection progress while a login is pending.
        if the attempt ends and `Ready()` is still false, show `Error()` and offer a retry. */
        bool Connecting() const;

        /* return the selected remote's connection error for display, or an empty string. */
        std::string Error() const;

        /* check whether playback commands can target the intended destination.
        local playback can remain available while a streaming server is offline. */
        bool CanControlPlayback() const;

        /* open the saved view and filters for the selected library. return `std::nullopt`
        while connecting or if the settings store cannot be opened. */
        std::optional<LayoutSettings> OpenLayoutSettings() const;

    private:
        struct Connection;

        struct Local {
            core::api::Library view;
            core::api::Listener listener;
        };

        Local WatchLocal(LibraryId id, core::api::Library view);
        Local& OpenLocal(LibraryId id);

        const SavedRemoteLibrary* FindTab(LibraryId id) const;
        mc_result Activate(bool retry = false);
        mc_result Connect(const SavedRemoteLibrary& remote, bool retry = false);
        void Refresh(LibraryId id);

        core::api::Context& context;
        std::function<void(bool libraryChanged)> changed;
        std::function<void(LibraryId, const mc_indexer_event&)> indexed;
        std::map<LibraryId, Local> locals;
        std::shared_ptr<LibrarySettings> settings = std::make_shared<LibrarySettings>();
        std::map<LibraryId, std::unique_ptr<Connection>> connections;
        LibraryId active = DefaultLocalLibrary;
        bool ready = false;
    };
} }
