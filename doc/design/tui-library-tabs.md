# Library tabs in the TUI

The TUI displays one library and uses one playback service at a time. Each
checked server gets a tab and connects at startup. Switching tabs reuses the sessions
so local playback can stream tracks from other libraries.

## Using tabs

The centered strip appears when at least one remote library is checked.
Press **Esc** to focus the command bar, then **Up** to focus the library
tabs. **Ctrl+T** focuses the tabs directly. Remap the shortcut with
`focus_library_tabs` in the key bindings view.

While the tabs have focus, the command bar keeps its usual shortcuts
and stays unfocused. **Left** and **Right** preview a library and
**Enter** selects it. **Alt+Left** and **Alt+Right** move the highlighted tab
one position and save the order immediately. Moving stops at the ends and
leaves the active library and playback unchanged. Remap these shortcuts with
`move_library_tab_left` and `move_library_tab_right`.
**Down** returns to the command bar. **Esc** returns to the original pane.
Moving the highlight never opens a connection. Clicking a library name
selects it immediately.

The strip uses the unfocused shortcuts bar background across the full row.
The selected library is underlined. While the tabs have focus, the underline
follows the preview and the name uses the theme's focused text color.
Leaving the strip returns the underline to the selected library
and its name uses the warning text color. Three blank cells separate
each name from the next status circle. When tabs overflow, ` < ` and ` > `
appear beside the first and last visible tabs on the sides with more libraries.
One empty cell separates each three-cell button from the nearest tab.
Click anywhere in the button to select the adjacent hidden tab.

Each name has a solid circle to its left. The local library and connected servers
use the theme's active text color. Other servers use its error color until
they connect, including after a manual disconnect or a failed login.
The indicators keep updating in the background. A server can still be
connecting or retrying while its circle shows the error color.
The local library tab shows sync activity even while browsing a remote library.
On the offline screen, press **F5** to retry or **e** to edit the selected
library's connection. You can also click either shortcut below the error.

The bottom command bar contains only shortcuts. In daemon mode the Local
tab reads **local library (daemon)**. With no checked remotes, the
[library header](../../src/musikcube/tui/app/window/LibraryHeaderWindow.cpp)
appears only during a local scan. It centers progress on the standard library
background and skips keyboard navigation. The library gets the full row
back when the scan finishes.

## Configuring libraries

The first group in Settings applies regardless of which tab is selected.
On narrow terminals the columns stack. Use **Tab** or the arrow keys to
reach settings outside the visible rows. In each editor, press **Alt+S**
(shown as **M-s**) to save or **Esc** to cancel.

- **Configure local library** shows directories and saved music paths.
  Enter opens a directory, Space adds it, and Delete or Backspace removes
  the selected path. Saving applies path changes together and schedules
  one scan. This overlay also controls startup sync, cleanup of missing files
  and visibility of hidden files.
- **Configure local server** sets the ports, password and transcoding options
  for clients connecting to this machine. It appears when the server plugin
  is available and **local via daemon** is off.
- **Configure remote libraries** lists connection names on the left and
  shows the highlighted library's settings on the right. Use **Up** and
  **Down** to preview without connecting. **Enter** selects or retries
  a checked library, **d** disconnects an open session, **r** removes a saved
  library and **Esc** closes the overlay.

Press **Space** or click a checkbox to change whether a library has a tab.
The TUI saves the change immediately.

- `[x]` shows the tab and connects in the background. New libraries start checked.
- `[ ]` hides the tab and stops the connection and retries, including on
  subsequent launches. The library stays in the list for editing. Hiding
  the selected tab switches to the local library.

Use **d** for a temporary disconnect. The tab stays checked and the TUI
connects again on the next launch.

Press **a** to add a library or **e** to edit the highlighted one. You can
also click a field to edit it directly. **Tab** and **Shift+Tab** move
between fields. **Alt+S** updates the profile in place and returns to the list without an
overwrite prompt. Saving a new
library starts a background connection and leaves the current library selected.
Changing connection settings replaces the session and starts a new login
if the library is checked. Pressing **Esc** or clicking another library with
unsaved changes offers to save, discard or keep editing.

The remote editor needs at least 18 rows and enough columns for both panes.
If the terminal shrinks, the editor keeps the draft until the window is
large enough to show it again.

On supported systems, **local via daemon** is a checkbox in local setup.
Switching it on hands playback and the server ports to the daemon. Turn
the option off and save before editing local paths. Selecting a remote
library from the strip or **Configure remote libraries** also leaves daemon mode.

## Selection and playback

[MainLayout](../../src/musikcube/tui/app/layout/MainLayout.cpp) owns
[LibraryConnections](../../src/musikcube/tui/app/util/LibraryConnections.cpp)
and at most one [LibraryLayout](../../src/musikcube/tui/app/layout/LibraryLayout.cpp).
The UI and the core use the same dispatcher.

`LibraryHeaderWindow` shows or hides itself as library and scan events arrive.
`MainLayout::OnChildVisibilityChanged()` reserves or releases the top row.
Changes to a tab label, connection indicator or track count redraw only the
header while its height stays the same.

1. Call `LibraryLayout::ConfirmPendingPlaylistEdits()` before switching libraries,
   changing daemon mode or closing the active library from the remote editor.
   Opening the editor, previewing a connection, renaming a library or editing
   an inactive profile keeps pending playlist edits intact. Cancel leaves the
   current library selected. Save continues only after the playlist write succeeds.
2. Highlight the selected tab immediately. A [managed context](../../include/musikcore/context.h)
   can still point to the previous library while the selected server connects.
   Cancel requests from the previous `LibraryLayout` and show connection status until the new
   library is ready. Block playback shortcuts when the requested destination
   is unavailable.
3. Reuse the [session](../../include/musikcore/library/remote-session.hpp)
   started when the profile was loaded or saved. A background connection
   finishing after the user has moved on cannot take focus or change playback controls.
4. For streaming, select local playback. For remote control, select the
   server's exact library as the [destination](../adr/0010-playback-destination.md).
   Create a `LibraryLayout` and restore the selected library's last view. Tabs do not retain live
   widget trees or independent cursor positions.

Network failures retry automatically. Explicit disconnect stops retries until
you select the server again, retry it, replace its connection or restart the TUI.
Disconnecting and renaming both preserve the session so a
[same-database reconnect](../adr/0014-remote-library-reconnection.md) can recover
queued tracks. Removing a profile or replacing its connection can leave its
queue entries unavailable.

Switching tabs still works if the TUI cannot save the selection. It logs a
warning and restores the last successfully saved selection on the next launch.

At startup, the TUI starts connections to all
checked servers, even when the local library or daemon is selected.
[Restored queue entries](../adr/0013-playback-session-identity.md) become
available as their servers connect. Playback skips entries that are still offline.

## Shared remote libraries

The TUI, WinAPI, AppKit and egui use `remote-libraries.json` under the
musikcube data directory. A missing file starts with Local alone. The clients
leave earlier settings and session files untouched and do not import them.

[The settings API](../../include/musikcore/settings.h) reads and saves one
`mc_remote_library_settings` snapshot. The `servers` array contains every
saved library. Each `mc_saved_remote_library` has an ID, display name,
playback preference and [session options](../../include/musikcore/library.h).
The `tabs` array lists IDs in display order and determines which servers to
connect at startup. It always includes Local (0). The selected ID must be
in `tabs`. Only egui resolves extra profiles that use the local server settings.
Other clients preserve these entries and their selection during profile edits.

The built-in Local tab uses the separate `RemoteLibraryConnectLocal` preference
in `settings.json`. The TUI, AppKit (**Use Local Daemon**) and egui (**Use local
daemon**) share this setting on Unix. With the local server enabled, switching
it on starts `musikcubed` and gives it the server ports and playback queue.
AppKit and egui keep their other library tabs available. Switching back to
Local reconnects to the daemon until the user turns the option off.

For example, this document opens Home and Local, with Home selected.
Studio is saved and unchecked.

```json
{
  "servers": [
    {
      "id": 1,
      "name": "Home",
      "host": "music.local",
      "metadata_port": 7905,
      "audio_port": 7906,
      "streaming": "Original",
      "encoder": "Mp3",
      "bitrate": 128
    },
    { "id": 2, "name": "Studio", "host": "studio.local" }
  ],
  "tabs": [1, 0],
  "selected": 1
}
```

On Windows musikcore protects the entire document with DPAPI and saves the
encoded result in the JSON field `dpapi`. On macOS and Linux the file contains
plain text, including passwords. New files grant read and write access only
to the owner. Removing a library deletes its credentials.

Each read returns a revision. During save, musikcore locks the file for
writers, checks the revision and atomically replaces the file. If another
client changed the shared settings, the write returns `MC_ERROR_STALE_SNAPSHOT`.
Restart the client to reload before editing again.

The default services use `DefaultLocalLibraryId` and `DefaultRemoteLibraryId`
in `settings.json`. The usual values are 1 and 2. The local ID selects the
database directory, for example `1/musik.db`. These IDs are independent of
the tab IDs in `remote-libraries.json`. Named settings such as `hotkeys.json`
also live directly in the data directory.

## Library session layouts

Desktop clients own `library-session-layouts.json` alongside the remote
library settings. The [shared C++ helper](../../src/musikcube/shared/LibrarySessionLayouts.h)
keys each view by frontend, tab ID (0 for Local) and database UUID. A renamed
profile keeps its view. A replacement database starts with a fresh view.

```json
{
  "tui": {
    "0": {
      "12345678-1234-4123-8123-123456789abc": {
        "LastLibraryView": "TrackFilter",
        "LastTrackFilter": "jazz"
      }
    }
  }
}
```

The TUI currently writes this file. Writers lock `library-session-layouts.json.lock`,
reread the latest document, update the affected view and atomically replace
the file. Other views survive the update. Removing a profile in the TUI
clears its layouts. Layout changes leave the profile revision unchanged.
The layouts are plain text on every platform and can contain search terms.

`LibraryConnections::OpenLayoutSettings()` returns an empty optional while
the library is connecting. If the store cannot be opened, the TUI logs
the error and uses the default view without persisting layout changes.

With session saving enabled, the TUI saves the active view and its filters,
category selection or directory root when `LibraryLayout` closes, including on
a library switch or normal exit. Disabling session saving skips both restore
and save. Category IDs are stored as 64-bit integers.

Version 4.0 starts with fresh browsing sessions. Version 3.0.5 shared one
`session.json` across libraries and recorded no database identity for its
category IDs or filters. The TUI leaves that file alone. Playback queue
restore uses the [playback service's separate file](../adr/0013-playback-session-identity.md).

Explicit [remote session options](../../include/musikcore/library.h) use SDK defaults
for latency timeout and version checks. The old advanced overrides apply
only to daemon mode. Supporting those overrides for named servers would
require an SDK decision about extending the options and updating bindings.

## Verification

- [Two-server integration](../../tests/integration/transport/remote-query-transport.cpp)
  covers profile validation, delayed and cancelled logins, session reuse and replacement,
  destination selection, startup after explicit disconnect, tab visibility and shutdown.
- [Library tabs](../../tests/ui/scenarios/library-tabs.js) exercises the
  production TUI with background logins on save and restart, saved checkboxes, keyboard and mouse
  navigation, a narrow terminal, wide labels, unsaved playlist edits and a
  fresh start with an existing 3.0.5 session.
- [Playback mode](../../tests/ui/scenarios/playback-mode.js) and
  [local daemon](../../tests/ui/scenarios/local-daemon.js) cover control
  routing, independent local and remote views across restarts, reconnect
  and daemon handoff.
