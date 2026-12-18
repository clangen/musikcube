# Updating experimental musikcore consumers

Rebuild applications, bindings and plugins with the same SDK and runtime.
The experimental version numbers remain 0.3 for applications and 0.1 for
plugins. Earlier builds with the same numbers have incompatible layouts and
callback signatures. Install the new host and plugins in a clean directory.
An old plugin can pass the version check and call `set_volume_async()` through
the slot it expects to hold `with_playback_async()`.

## Applications

- Open a local directory with `mc_library_open_local(directory, &library)`.
  This replaces `mc_library_create()` and `mc_library_options`. For a server
  library, use `mc_remote_session_open_library()` on a connected session.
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

See [ADR-0015](adr/0015-abi-layout-and-event-payloads.md) for the rules on
extending these layouts.
