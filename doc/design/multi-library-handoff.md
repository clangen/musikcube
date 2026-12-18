# Multiple local and remote libraries

## Starting point

Use branch `clangen/4.0.0-multi-local-library` in both `musikcube` and
`../musikcore-bindings`. The starting revisions are `bbc05ddfe` and
`ff4d3d9`. Keep work local. The maintainer will say when to commit.
Read both repositories' AGENTS.md files. The maintainer prefers small public
interfaces, named enums including flag groups, no unnecessary friendships and
short, sequential design discussions. This document tracks the agreed plan.
[ADR-0016](../adr/0016-library-context-ownership.md) records ownership.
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
4. **Remote reconnection.** Persist a UUID per database and send it during
   authentication. Preserve an open view and its filters on reconnect to the
   same library. A different UUID invalidates the old view. Never retarget
   old track references, results or in-flight writes across a connection
   change. Decide how to handle older servers without UUIDs and database
   clones. Keep the remote session responsible for connectivity.
5. **Release verification.** Exercise installed C and C++ SDKs, bindings and
   native apps on macOS, Linux and Windows. Update the migration notes and
   Doxygen reference. The experimental ABI stays at 0.3 during development.
   Rebuild all consumers together. Keep the matching bindings revision pinned in
   `.github/actions/test-bindings/action.yml`.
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

[ADR-0017](../adr/0017-library-status-and-observers.md) records identity and
observer semantics. See the [migration guide](../musikcore-sdk-migration.md)
for the changed ABI and binding calls. The CI pin targets bindings revision
`2a63a01`. Publish that revision before running remote CI.

- A view reports supported operations separately from connectivity. A lazy
  reader supports reads. Remote views also support edits. Writable local
  views add playlist events. Only a configured engine with an indexer
  advertises indexing.
- Playlist listeners can follow selection or observe an explicit writer.
  Both modes deliver on the caller's dispatcher. Scope changes still notify
  the affected view synchronously. Indexer events belong to the host context.
- Aliases share IDs even across independent filters. Reconnecting still
  gives the session a new identity. Rust IDs keep their library alive.

**Next step** is phase 3. Changing the selection can still interrupt
playback. Separate the queue's source from the selected browsing view.

## Reproducing the checks

From a configured release build, run the focused checks first, then the full
suite. See [testing](testing-design.md) for prerequisites and configuration.

```sh
cmake --build build/tests-release --target musikcube_tests --parallel
ctest --test-dir build/tests-release --output-on-failure \
    -R 'abi\.(arguments|dispatch)$|isolated_contexts|isolated_remote_contexts|managed_runtime|independent_library_workers|database_failure|installed_sdk'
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
  integration program and Carbon's `carbon.library` test passed. The C and
  C++ Doxygen tables contain both access modes. The C reference lists all
  four `MC_LIBRARY_CAPABILITY_*` values. Existing documentation and compiler
  warnings remain.
- The phase 2 macOS checks include delivery to 80 playlist listeners while
  the UI is idle, stale remote handles after reconnect, the Ratatui daemon
  and 37 egui scenarios.
- A separate macOS smoke test used one request-only context, 40 copies of
  the indexed test library and one writable view per copy. Select each view,
  submit one rating per library for track 1, clear the selection and drop
  all handles before dispatch. All 40 ratings matched on disk. The process
  grew from 1 to 41 threads and from 3 to 203 file descriptors. Both counts
  returned to baseline after delivery. Treat these as observations from one
  run. Include the cost of one thread per active library in desktop testing.
- The Linux x86-64 glibc 2.28 and Windows x86-64 GNU cross-compilers each
  compiled 13 representative C++ translation units in phase 1 and eight in
  phase 2. The Linux Rust workspace passed `cargo check`. The .NET integration
  project built for both targets.
  Native Linux and Windows execution remains open. The Windows Rust build
  requires the matching Windows SDK including `musikcore.dll`.
- Do not push or merge without authorization.
