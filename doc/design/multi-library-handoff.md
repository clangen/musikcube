# Multiple local and remote libraries

## Starting point

Use branch `clangen/4.0.0-multi-local-library` in both `musikcube` and
`../musikcore-bindings`. The starting revisions are `bbc05ddfe` and
`ff4d3d9`. Keep work local. The maintainer will say when to commit.
Read both repositories' AGENTS.md files. The maintainer prefers small public
interfaces, named enums including flag groups, no unnecessary friendships and
short, sequential design discussions. This document tracks the agreed plan.
[ADR-0004](../adr/0004-runtime-ownership-and-resource-lifetimes.md) records ownership.
[Release checks](musikcore-c-abi-lld-release.md#isolated-readwrite-contexts)
track the remaining platform work.

## Goal

A desktop app can keep dozens of local and remote libraries open, use one UI
dispatcher and switch tabs without interrupting playback. Each tab retains
a library view. Multiple views may point to the same music library. An app
can also use several contexts for separate callback loops.

## Agreed sequence

1. **Library ownership.** Open a local
   library synchronously from any thread with a named read-only or read-write
   mode. Pass the context when submitting work. Each independent library runs
   database work independently. Repeated writable opens share the database
   service and worker. Each open has independent source filters. An alias
   obtained from the context shares the selected view's filters. Keep one
   configured engine for application services. Maintain Rust and .NET callers
   alongside the native API.
2. **Events, capabilities and status.** Pass the library and callback context
   to playlist and other library-specific subscriptions. A background tab
   should receive changes even when another view is selected. Keep selection
   notifications on the context. Move library status onto the library.
   Distinguish availability from supported operations. Expose a fixed-width
   capability mask with named enum constants for read, write and indexing.
   Review Rust identifier ownership across aliases. Do not expose internal
   service identifiers as track IDs.
3. **Playback.** Selecting a browsing view should only change the default
   target for queries. Retain the source library in the queue, including
   after closing its tab. Play now may replace the queue and adopt the
   incoming selection's library. Appending to a populated queue from a
   different library should fail with a distinct library mismatch result.
   Different views of the same library are compatible. Keep one source
   library per queue. Keep the playback destination independent. Define
   persistence and restore behavior for nondefault libraries before shipping.
   Suggest an independent API/ABI review at this checkpoint.
4. **Remote reconnection.** Keep the view, filters, track references, results
   and local playback queue when the same session authenticates the same
   database UUID. Retire the view if the UUID changes. Never replay an
   interrupted request.
5. **Release verification.** Exercise installed C and C++ SDKs, bindings and
   native apps on macOS, Linux and Windows. Update the migration notes and
   Doxygen reference. The experimental ABI stays at 0.3 during development.
   Rebuild all consumers together. Keep the matching bindings revision pinned in
   `.github/actions/test-bindings/revision`.
   Remote CI needs the bindings revision published first.

## Review findings to preserve

- Before migration, reject unrecognized or newer databases. A current database
  with an empty version table must never fall through to a legacy migration
  that deletes tracks. Preserve valid pre-version libraries.
- A database locked by an external writer previously held the dispatcher for
  about ten seconds. Avoid blocking other library opens and report contention
  separately from I/O failures. Synchronous opens can still perform disk I/O
  and migrations. Apps can open on a background thread.
- Resolve aliases at open, reject multiply hard-linked writable databases and
  bind the reader and writer to the same file. Moving or replacing a live
  database is unsupported. Avoid per-query filesystem validation.
- Verify ownership when releasing the last handle during a pending request,
  cancelling a read and stopping a context. Never join a worker from itself.
  Test with overlapping track IDs, independent edits, retained results,
  cross-context use, selection changes and shutdown in either order.

## Phase 1 handoff

The phase 1 commits are `f5efb5182` in musikcube and `d5f4bcb` in the bindings.
The terminology sweep is `a78160707` and `4bb6104`, respectively. Keep the Ratatui
daemon test and `tests/ui/support/library.js` together. Rebuild .NET callers
using `LibraryEntry` for playlist entries. Keep the maintainer’s staging intact.

The public entry point is in [library.h](../../include/musikcore/library.h).
An app can open on a background thread, store the result in its tab and pass it
directly to requests on its UI context.

```c
mc_library *view = NULL;
mc_result status = mc_library_open_local(path, MC_LIBRARY_READ_WRITE, &view);
if (status == MC_OK) {
    /* submit requests with the tab's view and the UI context. */
    mc_library_destroy(&view);
}
```

Read-only opens defer SQLite access. Writable opens create or migrate the
database and can report contention immediately. The configured engine keeps
its writer exclusive. Retrieve its view from the context. A managed context
accepts explicit writable views and remote sessions as selections. Pass
read-only views directly to queries or select them on a request-only context.

- [Library](../../src/musikcore/library/Library.h) binds each local view to
  its dispatcher at construction. A read-only view starts its worker on
  demand. A writable view uses its service's dispatcher. Request code has
  no separate worker selection step. Empty remote pages use the existing
  completion path without creating a thread.
- [LocalLibraryService](../../src/musikcore/library/LocalLibraryService.cpp)
  shares a writer by file identity. A weak registration lasts through close.
  The migration and worker startup happen once per writer outside the registry
  lock. Independent opens do disk I/O synchronously on the calling thread.
- [Dispatcher](../../src/musikcore/runtime/Dispatcher.cpp) releases queued
  inputs promptly on cancellation. Running reads receive a stop request.
  Their completion waits for the worker to return. This lets the callback
  dispatcher safely release the last library reference.
- [SDK migration](../musikcore-sdk-migration.md) lists the C++, Rust and .NET
  calls. Some older experimental builds exported a two-argument function
  under the same C name. Use a clean rebuild of all consumers.

## Phase 2 handoff

[ADR-0012](../adr/0012-library-status-and-observers.md) records identity and
observer semantics. See the [migration guide](../musikcore-sdk-migration.md)
for the changed ABI and binding calls. Phase 2 is `d8cecca3d` in musikcube
and `2a63a01` in the bindings.

- A view reports supported operations separately from connectivity. A lazy
  reader supports reads. Remote views also support edits. Writable local
  views add playlist events. Only a configured engine with an indexer
  advertises indexing.
- Playlist listeners can follow selection or observe an explicit writer.
  Both modes deliver on the caller's dispatcher. Scope changes still notify
  the affected view synchronously. Indexer events belong to the host context.
- Independent views of the same library can share IDs across filters.
  Rust IDs keep their library alive. Phase 4 defines how reconnects affect IDs.

## Phase 3 handoff

Phase 3 is `074fed3d7` in musikcube and `62fe2f1` in the bindings.

[ADR-0013](../adr/0013-playback-session-identity.md) records the queue and
restart contract. Persistent UUIDs moved ahead of session restore. Schema
15 creates the UUID on writable open. Protocol 23 requires it during
authentication. There is no fallback for older servers or saved queues.

The local playback service owns its source and observes disconnections.
Browsing changes leave the queue alone. Playback owns a private
`playback-session.json` containing the UUID, IDs, row and time. The dispatcher
applies verified explicit local rows on a later dispatch pass. The app must
reopen and select explicit sources. A pending restore never initiates a
connection. Closing the app during metadata lookup or buffering preserves
the saved row and position. Stop, Clear or starting a new queue cancels
the restore. An empty insertion or failed verification leaves it pending.

Write the session file atomically at shutdown. Restore the configured local
source at startup and wait for authentication for a configured remote.
Verify explicit local IDs on the library worker, skip deleted rows and resume
only if the saved occurrence survives. The dispatcher installs the result
only while that restore is current. The queue retains its originating view
and metadata cache across snapshot replacement and same-library appends.
An empty stopped queue can adopt a source on insertion. A stopped queue can
also be replaced. Reject mixed sources or attempts to retarget active playback
with `MC_ERROR_LIBRARY_MISMATCH`.
Do not use the persistent UUID as a replacement for live ID checks.

## Phase 4 handoff

[ADR-0014](../adr/0014-remote-library-reconnection.md) records the reconnect
contract. Keep the original browsing view and its aliases when the same
session authenticates the same database. A changed UUID retires those views
permanently, even if the original UUID returns. An explicit session needs a
new view. A configured server gets a fresh view automatically.

Results, track references and the local queue retain the same `Library`.
The session advances its library version only on a successful change of
database UUID. The transport checks the socket version for individual
requests. A disconnect before a write reply can yield
`MC_ERROR_OUTCOME_UNKNOWN`. Refresh before retrying. No public ABI change
or extra lifetime management is needed.

The C++ and Ratatui apps still rebuild their browsing screens on remote
notifications. Preserving the cursor and visible rows in those apps is
separate UI work. Reuse state only if the retained and current views still
identify the same library.

Phase 4 is `3ca7ecf61` in musikcube and `ba2b43e` in the bindings.

## Phase 5 ownership review

CI uses the [pinned bindings revision](../../.github/actions/test-bindings/revision).

Any nonzero service mask reserves the one configured engine until
`mc_context_destroy()`, even after `mc_context_shutdown()`. A plugins-only
engine and a library-only engine cannot run together. Use one engine with
the combined services. Request-only contexts can coexist with it, use
independent libraries and control explicit remote playback destinations.
Each context owns its requests and callback delivery.

Settings stores and saved playback preferences are shared within the
process. Logging also has one process-wide destination. The engine
that starts logging receives its callbacks on its dispatcher.

[ADR-0004](../adr/0004-runtime-ownership-and-resource-lifetimes.md) resolves a case where a
request-only context changed another context's equalizer but received no
events. All 21 live plugin, output, equalizer and visualizer operations now
take the owning context. Equalizer listener registration requires the same
plugin service. Reject calls without `MC_SERVICE_PLUGINS` with
`MC_ERROR_UNSUPPORTED` before dispatch or listener registration. The server
uses seven operations on `mc_plugin_playback_service` for equalizer settings,
output selection and reload. The host supplies the owning context internally.

The managed runtime, Rust and .NET tests exercise the engine alongside a
request-only context. Check that rejected calls leave the engine unchanged,
listeners receive updates on the owner and the server can still read output
and equalizer state. Rebuild all consumers from the same SDK.

The ownership review is complete. The [installed C consumer](../../tests/integration/binary/consumer/managed.c)
now exercises failed startup with logging enabled, retry and both teardown
orders in `musikcore.integration.api.installed_sdk`. The
[release checklist](musikcore-c-abi-lld-release.md#isolated-readwrite-contexts)
tracks the remaining platform runs.

## Reproducing the checks

From a configured release build, run the focused checks first, then the full
suite. See [testing](testing-design.md) for prerequisites and configuration.

```sh
cmake --build build/tests-release --target musikcube_tests --parallel
ctest --test-dir build/tests-release --output-on-failure \
    -R 'abi\.(arguments|dispatch|shared_c|remote_query_transport)$|managed_remote|controller_selection|isolated_.*contexts|managed_runtime|remote_audio$|remote_versions|backend_parity|playback_commands|independent_library_workers|database_failure|installed_sdk'
ctest --test-dir build/tests-release --output-on-failure
python3 doc/generate-api.py
```

Install the `musikcoreSDK` and `musikcorePlugins` components into one clean
prefix and set `MUSIKCORE_SDK` to it. Use the sibling bindings checkout.
Run `cargo test --locked --workspace` in `rust/`. In the bindings root, run
`dotnet run --project dotnet/tests -c Release -- <runtime-dir> <fresh-profile>`.
The runtime directory is `share/musikcube` under the prefix on macOS and Linux
and `bin` on Windows. On macOS, build and test `cpp/carbon` with CMake.

## Verification and limits

- All 302 macOS Release CTest cases passed, including the installed C and
  C++ SDK consumers and the worker isolation regression. The Rust workspace
  passed 72 tests with one manual rendering benchmark ignored. The .NET
  integration program passed. The C and
  C++ Doxygen tables contain both access modes. The C reference lists all
  four `MC_LIBRARY_CAPABILITY_*` values. Existing documentation and compiler
  warnings remain.
- The phase 2 macOS checks include delivery to 80 playlist listeners while
  the UI is idle, remote result handling across reconnects, the Ratatui daemon
  and 37 egui scenarios.
- Phase 3 checks include UUID creation and persistence across migration and
  reopen, authentication rejection, deferred restore, missing local tracks,
  duplicate remote rows, closing during lookup and buffering, and switching
  browsing views while the headless output continues receiving remote audio.
  The Android debug build and 11 unit tests passed.
- Phase 4 tests exercise same-database reconnects, a changed UUID followed
  by the original UUID, retained track edits and a lost acknowledgement after the
  server committed a rating. Server request counts check for duplicate writes.
  The tests also cover reselecting a remote before dispatching its disconnect
  and a replacement going offline before the playback host runs.
  The Rust and .NET tests use real loopback
  sessions and the installed SDK.
- The Carbon app built. The full Carbon test passed earlier in phase 3.
  On the locked desktop both the earlier and revised builds failed to get
  window focus. A separate run of the library and playback subset passed.
  Repeat the full `carbon.library` test on an unlocked desktop.
- In three macOS runs with 100,000 occurrences of one track in an explicit
  library, selection returned in 0.07–0.09 ms and restore finished in
  10–14 ms. This exercises repeated IDs. It does not measure 100,000 unique
  tracks. Clearing a stopped queue released all five database descriptors
  held for its explicit source.
- A separate macOS smoke test used one request-only context, 40 copies of
  the indexed test library and one writable view per copy. Select each view,
  submit one rating per library for track 1, clear the selection and drop
  all handles before dispatch. All 40 ratings matched on disk. The process
  grew from 1 to 41 threads and from 3 to 203 file descriptors. Both counts
  returned to baseline after delivery. Treat these as observations from one
  run. Include the cost of one thread per active library in desktop testing.
- The Linux x86-64 glibc 2.28 and Windows x86-64 GNU cross-compilers each
  compiled 13 representative C++ translation units in phase 1 and eight in
  phase 2. The phase 3 check includes the audio queue, session and UUID code.
  Phase 4 cross-compiled 15 C++ files for each target, including
  remote requests, playback and managed selection. The extra Windows
  controller check used a temporary copy of `win32cpp/Image.hpp` with
  the installed Boost.GIL header and its variadic `any_image` syntax.
  Verify the unmodified application with its supported Boost version.
  The Linux Rust workspace passed `cargo check`. The .NET integration
  project built for both targets. WinUI C# compiled against the Windows
  App SDK with generated control declarations in place of the XAML compiler.
  Native Linux and Windows execution and a full WinUI build remain open.
  The Windows Rust build requires the matching Windows SDK including
  `musikcore.dll`.
- Do not push or merge without authorization.
