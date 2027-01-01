# Updating experimental musikcore consumers

Rebuild applications, bindings and plugins with the same SDK and runtime.
The experimental version numbers remain 0.3 for applications and 0.1 for
plugins. Earlier builds with the same numbers have incompatible layouts and
callback signatures. Install the new host and plugins in a clean directory.
The host now requires the expanded `mc_plugin_api` table even from plugins
that use only host callbacks. A matching experimental version alone does
not guarantee matching layouts.

## Applications

- Initialize each `mc_settings_store*` to null before opening a store.
  An occupied slot returns `MC_ERROR_INVALID_ARGUMENT` and retains the handle.
  Application and named store reads no longer save missing defaults or
  replace empty strings. Write explicitly to persist a fallback. Integer
  reads use the fallback for fractions and values outside the signed 32-bit
  range. Boolean values are separate from numbers.
- Treat `MC_ERROR_BUSY` from a media destroy call as a request to retry.
  If the provider reports busy during final close, the handle is cleared
  and the call returns `MC_ERROR_IO`.
- A local playlist change becomes visible to listeners only after commit.
  Register before submitting a write to observe it. Listeners added while
  delivery is pending skip that change. A failed write returns no playlist ID.
- Handle `MC_ERROR_NOT_FOUND` when deleting a missing playlist or rating a
  missing track. Remote clients need an updated server for this distinction.
  An older server can still report success for a write that matched no rows.

- Pass the context with `MC_SERVICE_PLUGINS` first to plugin management,
  equalizer, visualizer and output calls. For example, change
  `mc_equalizer_get_state(&state)` to `mc_equalizer_get_state(context, &state)`.
  Pass that same context to `mc_equalizer_register_listener()`. A context
  without plugin services returns `MC_ERROR_UNSUPPORTED`.
  `mc_output_set_transport()`, preamp and ReplayGain still save preferences
  process-wide. Apply them with `mc_output_reload(context)`.

- Keep browsing handles, filters and playlist IDs when the session reconnects
  to the same database. Reuse existing track lists and track references. An explicit
  session that connects to a different database requires opening a new view.
  These changes use the existing C functions and layouts.
- Rebuild all clients and plugins for the new `mc_library_status.uuid`
  and `mc_plugin_library_service.library_uuid` fields. Server protocol 23
  requires a lowercase version 4 `library_uuid` in the authentication
  environment. Upgrade the server before connecting a new client.
- Writable opens upgrade the database to schema 16. Back up the database
  before upgrading. Existing music and playlists are retained. The old
  saved queue has no source UUID and is discarded. Previous builds that
  reject newer schemas cannot open the upgraded file.
- Local queues accept tracks from multiple libraries. Replacing the queue
  leaves the current stream running even if its library is absent. Use
  `mc_library_is_same()` for live ID compatibility. A remote playback
  destination still accepts only its own tracks.
- All saved queues use version 2 of `playback-session.json`. Unversioned
  prototype queues are discarded. Listen for queue changes as libraries
  open. The restored queue can contain unavailable entries until then.
  Keep the remote session alive while streaming from that server.

- Remove `MC_CONTEXT_START_LOCAL`. A context with `MC_SERVICE_LIBRARY`
  starts on the default local view. Retrieve it with
  `mc_context_get_default_local_library(context, &library)` or
  `context.GetDefaultLocalLibrary()` without changing the selection.
  For a server, create an `mc_remote_session`, connect it with
  `mc_remote_session_connect_async()`, then call `mc_remote_session_open_library()`.
  Use `mc_context_set_library()` to select the resulting view if desired.
- Add the opening context as the first argument to
  `mc_library_open_local(context, directory, access, &library)` and
  `Library::OpenLocal(context, path, LibraryAccess::ReadWrite)`. Rebuild callers
  and regenerate bindings before loading the new runtime. Earlier binaries
  call the same C symbol with fewer arguments and are unsafe to mix.
- Use the opening context for requests on a local library and its results.
  Read-only views open on first read. Writable opens run synchronously on the
  context dispatcher when services are enabled. With `MC_SERVICE_NONE`, they
  run on the calling thread. Each open has independent filters. Writable
  views of one file share a writer until context shutdown, even after all
  handles close. Opening the file for writing in another context returns
  `MC_ERROR_BUSY`. Within one context, opening a different file for writing
  with the same database UUID also returns `MC_ERROR_BUSY`.
- Use `MC_INDEXER_SCAN_ALL` for normal scans, including path changes.
  `MC_INDEXER_SCAN_LOCAL` has been removed. `MC_INDEXER_REBUILD` keeps its
  existing value so the removed option cannot accidentally request a rebuild.
- Rebuild clients for the new layouts of `mc_saved_local_library` and
  `mc_library_settings`. Initialize `mc_saved_local_library.options` and
  `mc_library_settings.default_local` with `MC_LOCAL_LIBRARY_OPTIONS_DEFAULT`
  for new libraries. Preserve both fields when editing a snapshot. Startup
  scanning and missing-file cleanup default to enabled. To enable missing-file
  cleanup for an additional database, save exactly one entry for it. Unsaved
  databases retain offline tracks, including during migration. The old global
  `SyncOnStartup` and `RemoveMissingFiles` values are not imported.
- Replace context-only `mc_indexer_*` functions with `mc_library_indexer_*`
  calls that take the owning context and writable library first. Enable
  `MC_SERVICE_INDEXER` and check `MC_LIBRARY_CAPABILITY_INDEX`. In C++ replace
  `musikcore/indexer.hpp` and the `Indexer` wrapper with `musikcore/library.hpp`
  and methods on `Library`. For a batch edit use
  `mc_library_indexer_set_paths(context, library, paths, count)` or
  `library.SetIndexerPaths(context, paths)`. Adding, removing or replacing
  paths queues one local scan when the set changes. Register a listener
  before the edit to observe that scan.
- To track one request, use
  `mc_library_indexer_schedule(context, library, scan, completion, data, &request)`
  or `library.ScheduleScan(context, scan, completion)`. In C pass three null
  pointers after the scan type to omit completion. Identical pending scans can
  share work. Each accepted request with a callback completes once. Use
  `mc_library_indexer_cancel(context, library)` to cancel active and queued
  scans of that library. A cancelled pending request completes with
  `MC_ERROR_CANCELLED` without a scan event. Calling `mc_request_cancel()`
  on an accepted, unfinished scan returns `MC_ERROR_IN_FLIGHT`. Keep callback
  data alive through shutdown, which can report `MC_ERROR_OUTCOME_UNKNOWN`.
- Rebuild users of `mc_library_status` for the new `capabilities` field.
  `mc_library_read_status()` reads one view. Test the bits
  `MC_LIBRARY_CAPABILITY_READ`, `MC_LIBRARY_CAPABILITY_WRITE`,
  `MC_LIBRARY_CAPABILITY_INDEX` and `MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS`
  independently of connection state. Use `mc_context_read_library_status()`
  for the selection, including when no handle is available.
- Change C playlist registrations to
  `mc_playlist_register_listener(context, library, callback, data, &subscription)`.
  Pass `NULL` for the library to follow the selection. For a specific view use
  `library.RegisterPlaylistListener(context, callback)` in C++,
  `library.playlist_events(&context)` in Rust or
  `context.RegisterPlaylistListener(callback, library)` in .NET.
  To receive remote edits, update the server core and server plugin together
  and reopen the remote view. Older plugins can keep using the original
  playback remote table without the optional `library_changed` callback.
- Keep request IDs with the context that issued them. Treat them as opaque
  64-bit values. Waiting for or cancelling a request from another context
  now returns `MC_ERROR_NOT_FOUND` through the C API.
- Call `mc_playback_control(playback, MC_PLAYBACK_NEXT)` for a command.
  Use `mc_playback_seek(playback, seconds)` for a nonnegative position and
  `mc_playback_set_volume(playback, fraction)` for a value from zero to one.
  Both values must be finite. The C++ methods are `Control()`, `Seek()` and
  `SetVolume()`. Pause and resume now follow toggle shuffle directly. Recompile
  against the named commands. The Android WebSocket requests still use the
  strings `pause` and `resume`.
- The runtime owns each event until the listener returns. Check the type
  before reading the payload union. Read `event->payload.updates` for
  `MC_INDEXER_PROGRESS` and `event->payload.result` for `MC_INDEXER_FAILED`.
  Ignore unknown tags. Copy any data you need to keep before returning.
  The playback, play queue and equalizer unions currently reserve space for
  future data. Read the current state through the corresponding API.
- Include `musikcore/context.h` for application dispatch operations. Both
  application and plugin code get `mc_dispatch_fn` from `musikcore/abi.h`.
  Remove includes of `musikcore/dispatch.h`.
- Use the header's default initializer for each record. Remove manual size
  assignments from fixed values, views and snapshots. Regenerate native
  declarations and check hand-written offsets, including nested audio formats.
- Remove embedded NULs from C++ paths, URIs and identifiers. Wrappers reject
  these inputs before calling C. Locale lookups return the original key or
  the supplied fallback when the key contains a NUL.
- Continue pumping the context dispatcher on its owner thread. Calls from other
  threads may wait for that thread to run. Applications can still use
  `mc_context_post_async()` and `mc_context_post_sync()`.

## Plugins

Keep using `MC_PLUGIN_API_DEFAULT` after `mc_plugin_host_validate()` succeeds.
Define `MC_BUILDING_PLUGIN` for the plugin entry point. If the plugin calls
application functions directly or through C++ wrappers, link the same shared
musikcore as the host. This includes a playback remote that calls
`mc_playback_destroy()` on a handle it receives from the host.

Linking the CMake target `musikcore::musikcore` sets `MC_USING_SHARED`.
Other build systems must define it for plugins that link musikcore. The
initializer then records the application ABI and the address of
`mc_abi_version()` for the host to check before initialization. Keep
application calls out of the entry point. Plugins using only host tables
need just the headers and can leave `MC_USING_SHARED` undefined.

Plugin settings retain their existing default storage behavior. Registered
keys accept nonempty UTF-8 up to `MC_PLUGIN_METADATA_MAX_BYTES`. Integer
and number reads follow the application conversion rules.

Rebuild playback remotes against the expanded `mc_plugin_playback_service`.
Use its equalizer and output functions with the table's own `context`, for
example `playback->get_equalizer_state(playback->context, &state)`. The
application context stays inside the host.

Include `musikcore/plugin.h` for dispatch tables. The module's `mc_dispatch`
table is now `mc_plugin_dispatch_service`. Use
`MC_PLUGIN_DISPATCH_SERVICE_DEFAULT` to initialize it. The instance-bound
value is still `mc_plugin_dispatch`.

Include `musikcore/plugin/audio.h` for writable audio buffers. Instance handles
contain the instance and operations pointers. The operations table keeps its
size field. Update playback remote calls to use `control_async()` for commands
and `set_volume_async()` for volume. Use
`with_playback_async()` to obtain a playback handle for seeking. Read
`event->payload.track` for `MC_PLAYBACK_CHANGED_TRACK`. The playback snapshot
is available in `event->playback` for every change.

See [ADR-0011](adr/0011-abi-layout-and-event-payloads.md) for the rules on
extending these layouts.
