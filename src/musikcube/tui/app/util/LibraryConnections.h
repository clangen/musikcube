#pragma once

/* `MainLayout` owns one `LibraryConnections` for the TUI. it manages saved
remote profiles, selects the library to browse in the shared core context,
and routes playback to the local machine or the selected server.

use `Profiles()` alongside `LocalLibrary` to build the tabs. `Select()` opens
remote sessions on demand. switching away keeps a session alive so queued
tracks can still stream. */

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
    using ServerId = int32_t;
    inline constexpr ServerId LocalLibrary = 0;

    struct ServerProfile {
        /* include every saved field when checking for unsaved edits. */
        bool operator==(const ServerProfile&) const = default;

        /* compare the settings that determine whether an open session can be reused.
        changing the display name or playback destination alone preserves the session. */
        bool SameConnection(const ServerProfile& other) const;

        ServerId id = LocalLibrary;
        std::string name;
        std::string host;
        std::string password;
        int websocketPort = MC_REMOTE_DEFAULT_WEBSOCKET_PORT;
        int httpPort = MC_REMOTE_DEFAULT_HTTP_PORT;
        bool tls = false;
        bool allowUntrusted = false;
        bool transcode = false;
        std::string format = "ogg";
        int bitrate = 192;
        bool controlPlayback = false;
    };

    class LibraryConnections {
    public:
        /* the caller owns the core context and must keep it alive for the lifetime of this object.
        in the change callback, `MainLayout` closes the current `LibraryLayout` if
        `libraryChanged` is true and otherwise refreshes the UI in place. */
        LibraryConnections(core::api::Context& context, std::function<void(bool libraryChanged)> changed);

        ~LibraryConnections();

        /* load saved profiles and restore the last selection at startup.
        on first use, import the remote profile from the legacy settings. */
        mc_result Restore();

        /* save the selection for the next launch and update `Active()`. even after
        `MC_OK`, check `Ready()` before querying the library and check again in the
        change callback if the server is still connecting. */
        mc_result Select(ServerId id);

        /* stop the remote connection and automatic retries. keep the profile and
        session so queued tracks can recover when the user reconnects. */
        mc_result Disconnect(ServerId id);

        /* try the selected library again unless it is already ready or connecting. */
        mc_result Retry();

        /* delete a saved profile and release its session. switch to the local
        library if the removed profile was selected. */
        mc_result Remove(ServerId id);

        /* return true if saving this profile would reopen the active library.
        ask about unsaved playlist edits before applying such a change. */
        bool WouldReopenLibrary(const ServerProfile& profile) const;

        /* add a remote profile when its id is `LocalLibrary`, or update the matching profile.
        apply connection and playback changes immediately if the profile is selected. */
        mc_result Save(ServerProfile profile);

        /* release remote sessions and their listeners before shutting down the core context. */
        void Shutdown();

        /* return the saved remote profiles in tab order, including those never opened. */
        const std::vector<ServerProfile>& Profiles() const { return this->profiles; }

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
        std::optional<core::api::Settings> OpenLayoutSettings() const;

    private:
        struct Connection;

        const ServerProfile* Find(ServerId id) const;
        mc_result Activate(bool retry = false);
        void Refresh(ServerId id);

        core::api::Context& context;
        std::function<void(bool libraryChanged)> changed;
        std::vector<ServerProfile> profiles;
        std::map<ServerId, std::unique_ptr<Connection>> connections;
        ServerId active = LocalLibrary;
        bool ready = true;
    };
} }
