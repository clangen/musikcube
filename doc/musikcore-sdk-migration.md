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
- Writable opens upgrade the database to schema 15. Back up the database
  before upgrading. Existing music and playlists are retained. The old
  saved queue has no source UUID and is discarded. Previous builds that
  reject newer schemas cannot open the upgraded file.
- A browsing change leaves playback running. Use play now to start tracks
  from another source. Appending across libraries returns
  `MC_ERROR_LIBRARY_MISMATCH` (Rust `LibraryMismatch`, .NET `Status.LibraryMismatch`).
  Use `mc_library_is_same()` for live ID compatibility. A matching UUID
  alone does not establish compatibility between independent sessions.
- The playback session restores when its source UUID becomes available.
  Select an explicit library after reopening or authenticating it.
  Explicit local restore completes asynchronously. Listen for queue changes
  before selecting the library. Stop or clear cancels pending restore.
  Keep the remote session alive while streaming from that server.

- Rebuild local library callers and the runtime together. The experimental
  three-argument C function `mc_library_open_local(directory, access, &library)`
  replaces the separate factories. Earlier experimental runtimes also used
  this name for a two-argument function. Mixing those binaries is unsafe,
  even though the application ABI version remains 0.3.
- Use `MC_LIBRARY_READ_ONLY` for lazy inspection or `MC_LIBRARY_READ_WRITE`
  for synchronous creation, migration and editing. Open on a worker thread
  if disk access could stall the UI. Each open has independent filters.
  Repeated writable opens share one writer. The configured engine reserves
  its own database. Retrieve that library from its context.
- Use `Library::OpenLocal(path, LibraryAccess::ReadWrite)` in C++,
  `Library::open_local(path, LibraryAccess::ReadWrite)` in Rust or
  `Library.OpenLocal(path, LibraryAccess.ReadWrite)` in .NET. Each offers
  `ReadOnly` as well. Pass the context when submitting work. Selecting a
  library is optional. Keep callback state alive until completion, even if
  you close the tab first.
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
- Use `mc_library_is_same()` before passing IDs between views. Rust scoped
  IDs now accept aliases and retain their library until dropped. This can
  keep a writer open after you release the original library handle.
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
- All eight application listeners receive a borrowed event pointer. Check its
  type before reading the payload union. For example, read
  `event->payload.updates` for `MC_INDEXER_PROGRESS`. Ignore unknown tags.
  Copy any data you need to keep before returning. The playback, play queue
  and equalizer unions currently reserve space for future data. Read the
  current state through the corresponding API.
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
