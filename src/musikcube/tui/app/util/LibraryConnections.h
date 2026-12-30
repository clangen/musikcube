#pragma once

/* `MainLayout` owns one `LibraryConnections` for the TUI. it manages saved
remote profiles, selects the library to browse in the shared core context,
and routes playback to the local machine or the selected server.

use `Profiles()` to edit all saved servers. only profiles with `showTab`
appear alongside `LocalLibrary` and connect in the background. */

#include "LayoutSettings.h"
#include "../../../shared/RemoteLibrarySettings.h"
#include <musikcore/context.hpp>
#include <musikcore/library.h>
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
        /* the caller owns the core context and must keep it alive for the lifetime of this object.
        in the change callback, `MainLayout` closes the current `LibraryLayout` if
        `libraryChanged` is true and otherwise refreshes the UI in place. */
        LibraryConnections(core::api::Context& context, std::function<void(bool libraryChanged)> changed);

        ~LibraryConnections();

        /* connect visible tabs and restore the last selection at startup. */
        mc_result Restore();

        /* update `Active()` even if saving the selection fails. even after
        `MC_OK`, check `Ready()` before querying the library and check again in the
        change callback if the server is still connecting. */
        mc_result Select(ServerId id);

        /* swap two visible tab positions without switching libraries. */
        mc_result SwapTabs(size_t first, size_t second);

        /* stop the remote connection and automatic retries. keep the profile and
        session so queued tracks can recover when the user reconnects. */
        mc_result Disconnect(ServerId id);

        /* try the selected library again unless it is already ready or connecting. */
        mc_result Retry();

        /* delete a saved profile and release its session. switch to the local
        library if the removed profile was selected. */
        mc_result Remove(ServerId id);

        /* return true if saving this profile would switch or reopen the active library.
        ask about unsaved playlist edits before applying such a change. */
        bool WouldReopenLibrary(const SavedRemoteLibrary& profile) const;

        /* add a remote profile when its id is `LocalLibrary`, or update the matching profile.
        connect visible profiles when added, replaced or rechecked. hiding the
        selected tab switches to the local library. */
        mc_result Save(SavedRemoteLibrary profile);

        /* release remote sessions and their listeners before shutting down the core context. */
        void Shutdown();

        /* tab order includes local. the editor list includes hidden profiles. */
        const std::vector<ServerId>& TabOrder() const { return this->settings->order; }
        const std::vector<SavedRemoteLibrary>& Profiles() const { return this->settings->profiles; }

        bool HasRemoteTabs() const;

        /* return the selected profile id or `LocalLibrary`, even while the selection is offline. */
        ServerId Active() const { return this->active; }

        /* use this to decide whether to offer `Disconnect()` for a remote profile.
        a session stays open while connecting or waiting to retry. */
        bool IsOpen(ServerId id) const;

        /* check whether a remote session is connected without starting a login.
        the local library is always available without a remote session. */
        bool IsConnected(ServerId id) const;

        /* while this returns false, queries against the context could still reach
        the previous library. `MainLayout::IsLibraryConnected()` checks both `Ready()`
        and the core connection state before creating a `LibraryLayout`. */
        bool Ready() const;

        /* for a remote library, show connection progress while a login is pending.
        if the attempt ends and `Ready()` is still false, show `Error()` and offer a retry. */
        bool Connecting() const;

        /* return the selected profile's connection error for display, or an empty string. */
        std::string Error() const;

        /* check whether playback commands can target the intended destination.
        local playback can remain available while a streaming server is offline. */
        bool CanControlPlayback() const;

        /* open the saved view and filters for the selected library. return `std::nullopt`
        while connecting or if the settings store cannot be opened. */
        std::optional<LayoutSettings> OpenLayoutSettings() const;

    private:
        struct Connection;

        const SavedRemoteLibrary* FindTab(ServerId id) const;
        mc_result Activate(bool retry = false);
        mc_result Connect(const SavedRemoteLibrary& profile, bool retry = false);
        void Refresh(ServerId id);

        core::api::Context& context;
        std::function<void(bool libraryChanged)> changed;
        std::shared_ptr<RemoteLibrarySettings> settings = std::make_shared<RemoteLibrarySettings>();
        std::map<ServerId, std::unique_ptr<Connection>> connections;
        ServerId active = LocalLibrary;
        bool ready = true;
    };
} }
