# musikcore C ABI migration journal

## Branch checkpoint

Created `clangen/musikcore-c-abi-completion` from the current SDK migration branch.

- `3c3442ba9` records the ownership and borrowing guideline.
- `f64c0230f` adds context-owned selection, playback snapshots and live subscriptions, and the local indexer contract. It includes C ABI and loopback tests.
- `26b95d0bf` migrates cube callers to those contracts, removes direct playback-service and library-backend access, and extends the Browse TUI scenario.
- The full Linux Release suite passed all 44 tests. Browse, playlists, and remote loopback passed five consecutive focused runs. Native macOS and Windows verification is pending.

## Source-list parity

The Windows core target was missing the two playback and selection sources used by the SDK bootstrap. Added both to its manifest and compared the complete Unix and Windows core C++ source lists. A native Windows build is still pending.

## Remaining work

- Finish the app-facing settings, output, and runtime APIs, keeping view and overlay behavior in its existing subsystem.
- Make core runtime ownership and selection native to the public context. Remove the legacy startup and playback/library bindings as their responsibilities move into core.
- Verify that cube uses public headers and symbols, and run consumer, switch/reconnect, playback, and native acceptance tests.

## Output selection

Added driver and device discovery and selection to the public C ABI and header-only SDK. The C entry points live in the existing output implementation. Settings and the playback chooser overlays now consume copied names and device IDs instead of holding plugin objects. Selection rejects a stale driver name before applying a device change.

Verified all 44 Linux Release tests. The headless plugin test exercises SDK driver discovery, invalid selection, and fallback while reloading playback. The standalone ABI fixture verifies argument validation without an output runtime.

## Equalizer

The existing equalizer overlay now reads and writes public band snapshots. Core reuses the same preferences and reload path for the public ABI and the plugin environment. The overlay no longer looks up the plugin or edits its preference store.

All 44 Linux Release tests passed. In three consecutive focused runs, the Browse TUI scenario loaded the real equalizer plugin, changed a band, reset the gains, and opened Settings with the headless output selected. The C ABI fixture verifies the missing-plugin and invalid-gain cases.

## Playback transport

Settings and the existing playback chooser use the public SDK to select gapless or crossfade. Core enforces the WaveOut restriction when changing either the driver or the mode. Linux tests exercise the SDK mode round trip, ABI argument validation, and a headless Settings interaction that switches to crossfade.

## Preamp and replay gain

The preamp and replay gain overlays and the transport indicator use the public playback settings API. Playback and the API share the same configured gain values. Linux coverage includes settings round trips and rejection of invalid gains, and the Browse TUI scenario selects and displays track replay gain.

## Search and browse query types

The layouts now pass public match and sort values directly. Existing session files retain their stored match values. Sort labels live in the existing sort overlay, and cube no longer includes internal query headers. All 44 Linux Release tests passed, including selecting track-title sort from the headless Search view.

Browse, category search, and the playlist overlays use public metadata and category keys. Cube no longer includes the local database schema header. All 44 Linux Release tests passed.

## Visualizers

The chooser and hotkey use the SDK for discovery, show, and hide. Playback workers read one atomic selection and borrow plugin instances held by the registry. All 44 Linux Release tests passed, including the missing-plugin dialog and the standalone ABI export checks. The shipped Windows visualizer still needs native verification.

## Playlist notifications

Browse refreshes local playlist edits through public context callbacks. Deletion publishes the list change after the transaction scope closes. All 44 Linux Release tests passed. The loopback test covers event order and discards queued local events when the remote library is selected. Browse still exercises playlist editing through the headless UI.

## Queue readiness

The core queue can wait for due work independently of dispatch. Public remote sessions use this wait instead of polling, and shutdown interrupts it. All 45 Linux Release tests passed. The new queue test covers an earlier post interrupting a deadline, delivery remaining on the dispatcher, and cancellation of the wait.

## Library identity capture

Core selection and playback now capture backend identity directly. They no longer construct SDK wrappers or allocate temporary C handles to recover the identity. All 45 Linux Release tests passed, including the backend switch and remote generation tests.

## Managed runtime

The production C API can start the configured library, playback engine, and plugins through context creation. The context owns the runtime queue and wakes a blocking host for both immediate and delayed work. Shutdown stops producers before releasing the queue, and retained libraries keep their closed backend storage valid.

The public-only integration test started playback through Null output, delivered a delayed reload on the owner thread, and restarted the runtime while retaining a library handle. It passed five consecutive runs. Cube startup still uses the legacy entry point pending the equalizer notification cutover.

Cube now also uses the managed context for startup and core shutdown. The equalizer overlay subscribes to context dispatch, allowing the core and UI queues to run separately. All 46 Linux Release tests passed. The managed runtime, Browse, and playlist cases each passed six consecutive focused runs.

The managed loopback test exposed a no-op when reconnecting to an unchanged address. Reconnect now replaces that connection. The test proves playback rejects a reference after switching libraries, reads still use the retained origin while its connection remains open, and reconnect invalidates the old generation. All 47 Linux Release tests passed.

## Direct library selection

The managed context selects concrete local or remote libraries. Playback switches its queue and caches to the selected library, invalidates old queue snapshots, and clears delayed work tied to the previous library. Plugin metadata and indexing use the local library. `MasterLibrary` remains in older integration fixtures.

All 47 Linux Release tests passed. The managed loopback, runtime, and Browse cases each passed four additional runs, including the new stale queue snapshot checks.

Removed `MasterLibrary` and the legacy selection source after migrating the integration fixtures. The remote transport contract now exercises the managed context directly, and playlist notification ordering remains covered in the dispatcher contract. All 47 Linux Release tests passed.

## Typed preferences

Settings and Session now support typed reads and atomic in-memory batch writes through the C ABI, with explicit persistence. Search and Browse use the header-only preferences wrapper and retain their existing on-disk keys. The public runtime test covers scope isolation, text ownership, and invalid-batch rollback. All 47 Linux Release tests passed.

Startup, session navigation, theme, and remote settings now use public preferences. The remote editor applies endpoint fields as a batch and keeps the active connection when the endpoint is unchanged. The managed loopback test configures the endpoint through the public store. All 47 Linux Release tests passed.

## Server settings

The server overlay uses the public configuration API. Core and the provider share preference keys and defaults, and provider preference storage remains alive through shutdown. The native test verifies a configuration round trip with both listeners disabled. The Browse TUI test opens and dismisses the server overlay. All 47 Linux Release tests passed.

## Plugin catalog and settings

Cube uses public copied metadata and typed schema values for plugin discovery, enablement, and configuration. The existing schema overlay also renders advanced app preferences through the SDK. All 47 Linux Release tests passed. The headless Browse scenario edits the real Null plugin's sample rate and opens advanced settings.

Hotkeys now load and save through their public preference scope. The Browse scenario opens search with a fixture-specific override. Cube no longer includes the private preferences, plugin factory, or schema headers. All 47 Linux Release tests passed.

## Playback ownership

The managed runtime owns one playback engine directly. The engine opens its own public handles, and one registry tracks both handle validity and playback event subscriptions. Removed the private playback attachment and its duplicate lifetime token. All 47 Linux Release tests passed, including thread ownership, subscription lifecycle, and stale handle checks.

Library selection, remote reconnect, and local indexing now use the context-owned runtime directly. Removed the startup callbacks that attached these services to the context. All 47 Linux Release tests passed, including managed loopback and the four TUI scenarios.

## Shared preferences and paths

Cube uses public constants for settings shared with core and reads its application, home, and data directories through the C ABI. Persisted setting names are unchanged. The managed runtime test covers directory resolution and invalid arguments. All 47 Linux Release tests passed.

Theme reads, directory browsing, and hotkey backups use application-owned filesystem operations. All 47 Linux Release tests passed, including the Browse TUI scenario.

## Locale resources

Cube loads and selects the existing locale resources through the public SDK. Queries and UI share the same synchronized translation store, and C callbacks receive a snapshot outside its lock. All 47 Linux Release tests passed. The isolated managed-runtime fixture stages the English locale to check enumeration, selection, and fallback values.

## UI message queue

The application and core compile the same generic queue implementation, with a local copy in the Unix frontend. Cube no longer imports message queue methods from libmusikcore. All 47 Linux Release tests passed, including the queue unit contracts and four headless UI scenarios.

## Diagnostics

The managed runtime owns file logging and optional Piggy output. It delivers console logs on the context dispatcher through public callbacks. Cube's console consumes those records directly. All 47 Linux Release tests passed. The managed-runtime test checks delivery of a worker-thread log on the owner thread, and Browse opens the console and verifies a real library log is visible.

## Frontend utilities

Duration formatting is shared source and linked locally. Cube opens HTTP(S) links with the native desktop opener and passes the URL as one argument. Windows startup reads the plugin directory through the public paths API. All 47 Linux Release tests passed. Tests leave the system browser closed.

## Online features

Lyrics lookup and Last.fm registration use the context dispatcher and the existing HTTP implementations. The views no longer post private completion messages or receive callbacks from network workers. Last.fm error responses now complete the request, and linked credentials persist together. All 47 Linux Release tests passed, including unconfigured lyrics lookup and headless Last.fm dialog navigation. Live account authorization was outside the isolated fixture.

## Frontend linkage

Core's precompiled headers are private to its build. Cube drops legacy playback, database, networking, and plugin implementation headers. The rebuilt Linux executable has no dynamic imports from the private C++ core. All 47 Linux Release tests passed through the rebuilt frontend.

The frontend boundary test checks source includes and the real executable's dynamic import table. The playback contract now inspects public queue snapshots, so the last raw queue-list accessor could be deleted. All 48 Linux Release tests passed. The Linux production build also built the daemon and configured plugins.

## Installed application SDK

The Unix install now includes public C and C++ headers and a relocatable CMake target named `musikcore::musikcore`. Install rules use the configured runtime directory so an out-of-tree build packages its own binaries. All 49 Linux Release tests passed. The installed-SDK test relocates its prefix, builds external C and C++ consumers, and runs both against an indexed library. The standalone scan also passed for the full installed library and plugin set at glibc 2.28.

## Fixture seeder

The seeder starts the public managed context, waits on public indexer callbacks, and verifies the library through a public typed search. It no longer starts private services or builds a query directly. All 49 Linux Release tests passed. The ABI-only Debug build also passed all 26 ASan/UBSan tests after making the fault-injection fixture use matching allocation and destruction.

## Linux search benchmark

A 20-run benchmark used the installed Linux Release app and 30,000 tracks. Median and p95 in milliseconds were open 85.3/85.5, filter 380.7/380.9, next viewport 0.7/1.0, warm return 0.3/0.4, and cold jump 4.6/4.7. Median CPU stayed at 70 ms and median peak RSS was 32,620 KiB, 396 KiB above the historical paged run. Each benchmark launch resets the saved sort choice so earlier runs cannot change the fixture.

## Loopback audio

The Linux loopback test starts the real server, selects the remote library, and plays an indexed WAV through the HTTP stream and Null output. It checks that playback position advances. It also verifies that the log records the remote stream without its credential-bearing URI payload. All 50 Linux Release tests passed.

## Bridge cleanup

Removed the final fixture-only library opener from LibraryFactory. Its fault-injection probe lives with the tests and is compiled only when test targets are enabled. Standalone archives disable test targets. The unused raw file-copy and lyrics-availability helpers are also gone. All 50 Linux Release tests passed after this cleanup.

## Standalone Linux acceptance

A clean Zig Release build with tests disabled passed the public import audit and the glibc 2.28 dependency scan. CPack produced Debian and RPM packages. Both extracted runtimes passed the dependency scan and the combined headless search, queue, playlists, and Browse scenario. C and C++ examples built against the extracted Debian SDK and queried the indexed fixture. The combined scenario now restores the intended view and focus after playlist checks. Native macOS verification remains open. Windows and the provider SDK remain deferred.

## Managed lifecycle audit fixes

Shutdown now invalidates playback handles, saves the playback session before stopping the engine, and joins context-owned online requests and playback reports. Indexer access is dispatcher-thread only. Plugin teardown uses the session's initialized set, including providers disabled while running. The loopback contract checks that disabling the live server and shutting down closes its listener before context destruction.

The installed C consumer now starts a managed context with an explicit plugin directory and discovers the packaged Null output from outside the relocated prefix. The directory is selected before the process first discovers plugins. The native library fixture is linked into tests directly.

Remote track pages fetch immediately. Unloaded rows stay blank for 50 ms before rendering skeletons. Loaded rows can render as soon as metadata arrives.

## Async contract audit fixes

Category field results prepare borrowed views before dispatch. Online requests clear the caller's ID on rejection. Playlist mutations require an explicit library, and Cube retains the selected library through its playlist dialogs. Once mutation work starts, cancellation reports that it is in flight. Shutdown waits for local writes and reports an unknown outcome for remote writes that have no terminal reply.

Context destruction now returns its status and keeps the handle intact when shutdown fails. Request queue saturation and stale playback snapshots have distinct statuses.

Now Playing compares queue revisions and reads an origin-bound track result from the queue snapshot. The result shares the snapshot's ordered IDs, including duplicates. Cube no longer compares ID arrays or resolves queue rows against the currently selected library.

## Transport metadata rendering

Transport shows only playback state while the async track read is pending. A successful read restores the localized metadata format, with fallbacks for empty fields. The format test covers pending fields, separators, and dollar-prefixed metadata. The queue TUI test monitors startup for incomplete metadata output. All 51 Linux Release tests passed.

Transport and the window title now consume the playback engine's loaded track metadata through the public API. That restores mainline's data flow and removes the library reads after each track notification. A track change also respects the buffering display debounce. The indexed playback test covers in-memory tags, missing fields, and snapshot lifetime. The remote audio test verifies that the engine retains metadata during streamed playback. All 51 Linux Release tests passed.

## Transport transitions and PCM coverage

Transport now uses the stream and playback snapshot for its caption. Immediate starts stay in buffering until audio is consumed. An intentionally prepared track still shows paused. The separate buffering timer is removed, and a buffering track can expose loaded metadata before playback starts. French, Italian, and Japanese now substitute the live state in their captions.

The headless transport scenarios for both playback modes hold output for 900 ms and checks buffering with the title, playing, pause, resume, and stop. A test-only paced PCM output also verifies sample continuity at a gapless boundary and opposing gain envelopes during an automatic crossfade. All 55 Linux Release tests passed.

## Track result and request review

Browse and Directories submit typed category and path selections. A shared app request helper carries the selected library across retries, cancels replaced requests, and ignores stale replies. The request test delivers the older reply last and covers submission rejection, completion retry, and teardown. TrackListView retains selection and viewport presentation.

Search now uses the same request lifecycle. Typing invalidates the previous completion immediately, and the input debounce starts the replacement query. Browse and Directories use one TrackListView::Show entry point with typed sources. Now Playing keeps the existing origin-bound queue snapshot and revision comparison.

Lyrics uses playback's loaded title and artist and requests only embedded lyrics from the library. Playback separates track changes from stream progress and clears canceled startup tracks. Local and remote projection parity includes embedded lyrics. Older servers that omit projections may return no embedded lyrics and use the online fallback.

The application now tracks input polling requests per window, so releasing one request leaves other visible page loads responsive. The skeptical review caught the polling registry's destruction order, duplicate startup notifications, and remote lyrics support. Regression coverage includes stale selection replies, startup cancellation, remote lyrics projection, and headless lyrics changes through playback and stop.

Replacing the terminal input timeout with an event-driven wait is deferred.

The major release accepts the older-server embedded lyrics limitation.

## Daemon and Unix export boundary

`musikcubed` now runs a managed public context. libev wakes the owner loop for
dispatch and handles termination and rescan signals. The daemon selects the
local library on startup without changing the library saved by the app.

The Unix linkers enforce the checked-in core C ABI list and each plugin's
declared entry points. Both shipped executables export no symbols. Tests that
need private core code link a test-only archive built from the same objects.
The Linux Zig Release suite checks the built binaries, the installed SDK, and
the foreground daemon lifecycle. Native macOS verification is pending.

The review follow-up separates daemon ownership from its ready PID file and
waits for the child to report readiness on background startup. It removes
Piggy and its settings. ELF executables and their UI queue objects compile
as PIC to prevent GNU copy relocations from creating exported definitions.

The server now asks encoder plugins for streaming or blocking interfaces
through the SDK virtual interface. SDK version 22 requires plugins to be
rebuilt. This avoids cross-module RTTI while retaining the export boundary.
