# musikcube for egui

See the [build instructions](../src/musikcube/egui/README.md). Run commands from the repository root.

## Using the app

- Open **Settings → Local Libraries…** to create a library with **New**.
  Type its name in the list, add music directories and choose **Apply**.
  Select an existing name to edit it. The default local library has a fixed
  name and cannot be removed. Check a library to show its tab. Removing an
  entry leaves the database and music files on disk.
- To attach a library from another installation, choose **Open…** and
  enter the directory containing `musik.db`. Back up the database before
  confirming **Open in Place**. An upgrade can prevent older versions from
  opening it. If a saved database goes offline, reconnect its drive and
  choose **Reconnect** to retry.
- Open **Remote Libraries** with the tab bar **+**, the Settings menu, or
  Command/Ctrl+Shift+K. Choose **New** to add a server. Check the libraries to
  open and choose **Apply**. The app restores open tabs, order and selection
  on launch. Command/Ctrl+K still reveals the playing track.
- Drag tabs to reorder them. Use the arrows or scroll over the strip to reach
  hidden tabs. Right-click a remote tab to switch between **Stream to this computer**
  and **Control playback on the server**. Each tab remembers its mode.
  You can also **Disconnect**, **Reconnect**,
  or **Edit Connection…** without switching tabs. Click **×** or middle-click and confirm **Close tab**
  to disconnect and hide the tab. Reopen it from **Remote Libraries**. Queued
  tracks from that server stay unavailable until it reconnects.
- **Settings → Appearance** defaults to **System**.
  Choose **Light**, **Dark** or **Gruvbox** to override the system palette.
  All palettes use translucent panels, rounded sidebar highlights and
  background blur where available.
  Playback controls start on the left, with the artwork beside them.
  Enable **Flip transport controls** to put the controls on the right and the artwork on the far left.
  Preferences are saved in `egui-appearance.json` beside the connection settings.
- **All tracks** shows every source and a combined playlist list. Click a source
  or its chevron to browse it and expand or collapse its playlists. Each tab
  remembers its open branches. Clicking the selected source again keeps filters
  and track selection intact. **Now Playing** opens the play queue.
- Hover a writable source and click **+** to create a playlist for that source
  without switching views. The **+** beside **Playlists** creates a global playlist.
  Dragging a track over an incompatible source playlist shows a blocked cursor
  and does not accept the drop.
- Library filters categories progressively in the order you select them.
  Earlier category lists stay fixed; changing an earlier choice clears later ones.
  Accent, yellow, and red panel borders mark the first, second, and third choice.
  Any **All …** entry resets every category and clears search to show all tracks.
  Selecting **All tracks** also clears search. Switching to a named source
  keeps the query. Escape or the clear button clears only the text.
  Editing a nonempty query from a playlist or the play queue opens the full library.
- Click selects a track. Shift selects a range; Command/Ctrl toggles individual
  rows, and Command/Ctrl+A selects all tracks. Playlist and queue actions apply
  to the selection in displayed order, including duplicate track entries.
  Double click or Enter plays the focused track. Arrow keys navigate the
  focused track list; Shift extends the selection. Command/Ctrl+F focuses search.
  Global media controls continue to work while the window is minimized or hidden.
- Command/Ctrl+Plus (or Equals) and Minus scale the whole interface;
  Command/Ctrl+0 restores its original size.
- Light and Dark use blue for selected rows and a brighter blue for the playing
  track and its categories. Gruvbox uses olive and gold. A thin outline marks
  a playing row that is also selected. The entire playing track row, its
  matching categories and each category’s “All” row use bold text.
- Click a metadata heading to sort or reverse. Drag any heading, including **#**, to move it to the orange insertion line. Drag the divider between headings to resize them.
  Drag the sidebar or category divider to resize its pane.
- Category scrollbars cover the full result count. Unloaded names show skeletons;
  scrolling directly to a distant position loads that page without fetching every
  preceding page.
- Category panes support Shift and Command/Ctrl multi-selection. Type while a
  category pane is focused to filter its names and the related panes/tracks;
  Backspace edits the filter and Escape clears it. Double-click a category or
  press Enter to play its matching tracks. Drag categories onto playlists to
  append their matching tracks, respecting the active search and category filters.
- Drag tracks, categories or entire playlists onto **Now Playing** in the sidebar
  to append them. You can also right-click a playlist and choose **Add to queue**.
  Local and streaming tabs share one queue that can mix tracks from several
  libraries. Each tab with **Control playback on server** shows and controls
  its own server’s queue. Switching tabs keeps the queue view open and leaves
  playback running. The **Library** column shows where each track comes from.
  Rows from disconnected libraries are shaded. If the library name is unknown,
  the column says **offline**. You can still move or remove these rows.
  Right-click **Now Playing** to clear it.
  Track drags keep the selected order. Category drags use the active search and
  category filters. Playback continues without switching the displayed page.
- Track menus provide Play, Play next, Add to queue, and Add to playlist.
  Drag selected queue or manual playlist rows to move them together. Delete removes
  selected entries from a queue or manual playlist.
- Click **+** beside **Playlists** and choose **Regular playlist** to name it
  inline. Choose **Rename playlist** from its context menu to edit the name.
  Press Enter to save. Escape, clicking away, or switching sources or libraries
  cancels the edit. Playlist menus also provide Delete.
  Accepted drag-and-drop changes are quiet; errors stay visible.
- Open **Settings → Activity log** to review playback errors and warnings from
  this session. Scroll up to pause automatic scrolling. Select messages and
  press Command/Ctrl+C to copy them, or use Command/Ctrl+A to select all.
- The top row of the player contains Shuffle, Repeat, Mute and Visualizers.
  The bottom row contains Previous, Play/Pause, Stop and Next. After Stop,
  Play starts at the top of the current track list. After Pause, it resumes
  the current track. The monitor button toggles a single visualizer or opens
  the chooser when several are available.
- Track details appear beside the artwork, with volume on the right and
  playback position below. Hover over the details to read long titles and credits.
- The toolbar contains Equalizer and Settings. Equalizer changes apply live.
- Open **Settings → Advanced settings** to change queue restore, automatic
  playback, crossfade duration, track lookup timeout, local scans, or the AudD
  lyrics token. Select **Apply** to save changes to this computer's musikcore
  profile. The token is masked in the editor and stored as plain text in the profile.
- In **Local Libraries**, each library has its own **Scan on startup** and
  **Remove missing files from the library** preferences. Both start enabled.
  Startup scans cover visible local tabs. Applying changed music directories
  also starts a scan. **Stop scan** keeps updates already processed.
- Changing the output driver in Audio settings applies immediately so its
  devices can be enumerated.

**Remote Libraries** stores a name, host, WebSocket and audio ports, TLS settings
and password for each server. **Use local server settings** fills in the connection
details from this computer's server configuration. Control playback
on the server or stream to this computer. For streaming, choose original files,
transcode only unrecognized formats, or always transcode. Pick an encoder and,
for lossy formats, a bitrate.

The TUI, AppKit and egui share [library settings](design/tui-library-tabs.md#shared-library-settings)
in `libraries.json`, including tab order and selection. Each database stores
its own music directories. The older experimental `remote-libraries.json`
file is left untouched.
The data directory is `%APPDATA%/musikcube` on Windows and
`$XDG_CONFIG_HOME/musikcube` or `~/.config/musikcube` on Unix.
Windows protects the file contents with DPAPI. Unix builds store passwords
as plain text and create the file with owner-only access.
Set `MUSIKCUBE_GUI_CONFIG` to use an isolated directory for the file.

On macOS and Linux, enable the local server first, then choose **Settings → Use
local daemon** to start `musikcubed`. The Local tab controls the daemon and
playback continues after you exit. Turn this off to edit the default library's
directories or server settings. Other local libraries remain available in
egui. The TUI and AppKit share this preference. If the daemon
is installed separately, put it on `PATH` or set `DaemonExecutablePath` in
`settings.json`.

**Settings → Server settings** controls incoming connections to this computer. Enable
both listeners together, set their ports and password, and configure IPv6,
transcoding limits, caching and whether to finish transcoding before streaming.

Artwork is cached locally by source, cover, album, and artist. Cache reads,
image decoding, writes, and eviction run off the UI thread. The cache budget
is 256 MiB; malformed cached images are fetched again. With an isolated
profile, cache files stay under it; otherwise macOS uses
`~/Library/Caches/musikcube-egui/artwork`. `XDG_CACHE_HOME` is also supported.

The track summary sits above the track list, centered over the spectrum.
The spectrum is separate from EQ. It has fast attack and gradual
decay, and its repaint timer stops after playback and the remaining tail end.
Set `MUSIKCUBE_REDUCED_MOTION=1` to disable UI transitions; macOS's Reduce
Motion setting is also read at startup.

### Smart playlists

Click **+** beside **Playlists** and choose **Smart playlist**. Set its name,
source, sort order and optional limit. A global playlist evaluates all sources
even if you are browsing just one. **+ Rule** adds a comparison. **+ Group** nests
conditions with their own **Match all rules** or **Match any rule** choice.
**Not** reverses the matching rule or group. Enter dates in local time as
`YYYY-MM-DD` or `YYYY-MM-DD HH:MM:SS`. Removing the last top-level rule includes
all tracks from the chosen source. Empty nested groups need a rule or removal.

The match count includes the limit. **Refresh** discovers new indexed tags and
recounts without discarding edits. A lightbulb marks smart playlists. They appear
first, with each group sorted alphabetically. Right-click a smart playlist to **Edit rules**
or choose **Save as regular playlist** on the open result to create a manual playlist.
You can drag tracks from a smart playlist into a compatible manual playlist.
Smart playlist actions require a writable library with smart playlist support.

## Entry points

```sh
cargo run --locked -- --indexer
cargo run --locked -- --remote HOST
cargo run --locked -- /path/to/file.wav
```

The last form opens the small standalone URI-player example. `--remote` uses
the first saved profile matching the host, or default ports and an empty
password for a new host.

## Tests and captures

Tests use real SDK requests, tagged silent audio, and isolated profiles. They
do not use the user's music database. Fixture generation requires `ffmpeg`.

```sh
node tests/scripts/egui/check.js
```

This runs formatting, unit tests, adapter/integration checks, real decoder
playback through Null output, authenticated loopback HTTP playback/artwork,
and pointer/keyboard UI checks. Tests cover
stale completions, row continuity, contextual categories, playlist duplicates and
mutation serialization, source-bound dialogs, selection/playing visuals,
minimum-size dialogs, independent library paths, reopening a library in place,
playback controls, artwork caching, and idle repaint
behavior. Rust tests live under `src/musikcube/egui/tests`; scripts and generated data live under `tests/scripts/egui` and `build/`.
The `checks` feature adds test CLI entry points to a development binary.
On a desktop with one visualizer installed, set `MUSIKCUBE_TEST_VISUALIZER=1`
to exercise the visualizer button and external window closure during UI checks.
The native window can briefly take focus.

To capture settled GPU-rendered reference states, first run the checks and
choose their generated `build/integration-*` profile:

```sh
cargo build --locked --features ui-tests
node tests/scripts/egui/capture.js "$PWD/build/integration-EXAMPLE"
```

Captures are written under `build/captures/`. The capture waits for animation
and sizing to settle, saves one frame, and closes through normal shutdown.
Set `MUSIKCUBE_CAPTURE_SIZE=minimum` for 800×490 captures under
`build/captures-minimum/`. Normal builds include no capture behavior.

The configured remote can also be checked without playlist mutations or
playback commands. Point the engine at a disposable profile and the frontend
at the directory containing the saved connection:

```sh
XDG_CONFIG_HOME="$PWD/build/remote-check" \
MUSIKCUBE_GUI_CONFIG=/path/to/frontend-profile \
  cargo run --locked --features checks -- --verify-remote
```

## Local builds

On Windows, Linux and macOS, CMake includes egui when `rustc` and `cargo`
are available at configure time. The Rust bindings also require libclang.
On Windows, [the build scripts](build-windows.md#build-apps-incrementally)
can install missing tools under `build/tooling` with your permission.
Run `cmake --build <build-directory> --config Release --target musikcube-egui`
to build just the player and its dependencies. Configure with
`-DMUSIKCUBE_BUILD_EGUI=OFF` to skip it.

After building the native players, you can also run `node script/build-egui.js` to build
egui in `bin/release/`. For Debug, build the native Debug configuration first
and run `node script/build-egui.js --debug`. Both builds use the checkout's
headers and share the core and plugins in the matching directory. Windows
also needs the import library from the corresponding CMake build.

## Distribution archives

For a standalone archive, supply an installed SDK with `--sdk` or set
`MUSIKCORE_SDK`. Packaging options default to the SDK in `build/sdk`.

```sh
node script/build-egui.js --sdk build/sdk
```

To package an existing CMake Release build, use `--package-only` with the
SDK from the same build. This takes the executable from `bin/release/` and
applies packaging changes to a copy. With `--package-only --zig`, Linux
x86-64 CI takes the player from `build/distribution/bin/release/` and
checks the glibc ceiling without linking the player again.

By default the script builds a release frontend with Cargo symbol stripping, stages it
under `build/package-stage/`, and archives it under `build/dist/`. Use `--sdk PREFIX` to select
another installed SDK and `--output DIRECTORY` for another archive destination.
Pass `--stage-only` to build the same runnable folder and skip compression.
Use `--stage-only --stage-bin` to stage the packaged player in `bin/release/`.
The SDK must include its public headers, core library, plugins, and runtime
dependencies. Headers and build caches are not included in the app archive.
Diagnostics are retained in `build/distribution.log`.

```text
musikcube-egui-<version>-<platform>-<arch>/
  musikcube-egui
  musikcore/
    libmusikcore.dylib       # libmusikcore.so on Linux
    plugins/
    lib/                    # SDK runtime dependencies, when supplied
  build-info.json
  README.txt
```

On macOS and Linux the loader checks the executable's directory first,
followed by `musikcore/` and `musikcore/share/musikcube/` inside it. Development
builds can also use the parent directory and the SDK path recorded at build time.
Archives omit the absolute SDK path. Plugin discovery follows the same order and
reports a missing plugin directory so the app never mixes two runtime versions.
`MUSIKCORE_PLUGIN_DIR` remains an explicit plugin override.

macOS archives use tar.gz, verify bundled dependencies, and apply ad hoc signing.
Linux archives use tar.gz and require `patchelf`, `readelf`, and `strip`.
The packager sets relative RUNPATHs for the executable and shared objects,
checks their direct dependency closure, and records the glibc baseline in
`build-info.json`. Use `--max-glibc VERSION` to enforce a release target.
The final Rust linker and SDK both affect that baseline. Target systems need
an X11 or Wayland session with working OpenGL drivers and system CA
certificates for verified HTTPS. Optional audio and desktop integration
plugins use their respective host libraries.

Linux x86-64 CI uploads egui separately as
`musikcube_<version>_linux_egui_x86_64-<commit>.tar.gz`. Extract it and run
`./musikcube-egui` from the extracted directory.

On Linux x86-64, run `node script/build-egui.js --zig` to use the
repository's pinned Zig wrapper for Cargo's final link. This
defaults to a glibc 2.28 ceiling. It requires a compatible native SDK.
Omitting `--zig`
uses Cargo's normal linker selection.

On Windows, run the same script from the Visual Studio Developer PowerShell
used to build the sample. The ZIP puts `musikcube-egui.exe`, `musikcore.dll`, the
vendor DLLs, and `plugins/` together at the top level of the app folder.
Extract the whole folder before launching. Install the Microsoft Visual C++
x64 Redistributable if Windows reports that `VCRUNTIME140.dll` is missing.

macOS is validated by extracting and playing silence from another working
directory, with spaces in the extracted path and no loader/plugin overrides.
Remaining release validation:

- TODO(macOS): Developer ID signing/notarization and minimum deployment-target validation for a public signed release.
- Linux: verify the graphics stack and HTTPS trust on the target distro.
- Windows: verify the Visual C++ runtime prerequisite and code signing on a clean host.
