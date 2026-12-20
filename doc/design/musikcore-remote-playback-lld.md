# Playback destination selection — SDK, wire protocol and acceptance

Status — implemented with acceptance work in progress. The [HLD](musikcore-remote-playback-hld.md) defines Local and Remote modes. The verification section records the scenarios exercised so far.

## Select the destination once

One context owns the application playback destination. All existing and future application `mc_playback` handles observe and control that destination. Widgets can keep their handles and subscriptions for their entire lifetime. Only configuration resolves a backend.

| Choice | How the SDK resolves it |
| --- | --- |
| Local, the default | Use the context's existing engine. `MC_SERVICE_PLAYBACK` supplies it. Remote-library tracks use the existing HTTP media locator, local decoder and local output. |
| Remote, an explicit server library supplied | Use that library’s authenticated connection. The browsed library stays selected. Reject local, disconnected or retired libraries. |
| Remote, context attached to an explicit remote library | Use the authenticated connection associated with the library the GUI already attached using `mc_context_set_library()`. Keep the service and refresh its playback state on reconnect. A production controller-only context can attach an explicit session's library and select Remote with `MC_SERVICE_NONE`. |
| Remote, otherwise | Use the context's configured remote service, independent of the current browsed library. Require `MC_SERVICE_LIBRARY`. Reuse the existing connection or join/start its connection attempt on explicit selection. No additional control socket or password prompt. |

The application can configure playback from any ordinary thread. Calls from workers wait for the dispatcher.

```c
typedef uint32_t mc_playback_destination;
enum {
    MC_PLAYBACK_DESTINATION_LOCAL = 0,
    MC_PLAYBACK_DESTINATION_REMOTE = 1
};

MC_API mc_result MC_CALL mc_context_configure_playback_destination(
    mc_context* context, mc_playback_destination destination, const mc_library* server_library);
```

Reject an invalid destination, absent configuration or unavailable required service before changing the current selection. Return `MC_OK` when the configuration is accepted. Starting a connection never waits for authentication or an overview. Keep the selected endpoint identity through subsequent library changes. A caller can pass a connected server library explicitly when the playback server differs from the browsed library. Do not select a different library or use `mc_context_reconnect_remote_library()` just to enter Remote mode. Reconnecting disrupts other users of the connection. [Managed runtime](../../src/musikcore/runtime/ContextManagedServices.cpp) · [Explicit sessions](../../src/musikcore/api-impl/sdk/remote-session.cpp) · [Controller-only example](../../src/examples/core-remote.c)

Switching the destination advances an internal selection generation, detaches the previous observation and publishes the new availability through existing playback subscriptions. It sends no playback command. A repeated choice on the same ready destination is idempotent. Bind commands, queued work, queue views and reads to the destination captured at admission. Work still queued for a lost connection can be discarded. A command already sent may execute on the previous player. Never redirect it. On disconnect clear current availability, stop extrapolating and notify. If the same service reconnects to the same configured endpoint, capture its new socket generation, request fresh state and resume observation. Do not replay commands or accept stale queue actions. If the explicit session is destroyed or its endpoint changes, show Unavailable until the user selects a valid destination.

## One-call application controls

Keep `mc_playback_control()`, `mc_playback_play_result()`, `mc_playback_use_track()` and the existing queue-mutation signatures wherever their types already describe the action. The C++ wrappers remain header-only and move-only where they own a handle. The UI can ignore a successful return and continue servicing input. There is no public request ID, completion callback, cancellation object or per-command status to retain.

| At the call boundary | Result |
| --- | --- |
| Invalid input or known stale destination, queue or origin | Return the existing error before forwarding. Absolute seek takes finite nonnegative seconds, volume takes a finite fraction in [0, 1]. Preserve current meanings of no-value controls, skip, pause/resume and mode toggles. |
| Local | Execute through the owner-thread engine as today and return its actual immediate result. Startup or a device failure may still occur later. Preserve useful side effects already observable immediately on the local engine. |
| Remote | When the selected connection is Ready, validate/copy or retain the input, admit the send on that connection and return `MC_OK`. A known disconnection, unsupported peer, full send budget or definite local send rejection returns an immediate error. Never wait for a remote reply or block the UI on encoding a large result. |
| After a successful return | Treat the call as a best-effort request. Playback state and queue observations drive the UI. A peer may reject it later, the server state may change concurrently, or a connection may fail after possible execution. Acknowledge the uncertainty through ordinary availability/observed state, without retrying the command. |

This is a deliberate clarification of the experimental public header. Local implementation and immediate error reporting stay intact. Portable callers must not infer “the server executed this” from `MC_OK`, or expect a snapshot read immediately after sending to show the new track. If the SDK knows the operation cannot be admitted, report the specific local error. If it only learns about rejection later, use existing context diagnostics for the command name and reported reason, and refresh authoritative state. A delayed rejection from a previous destination cannot change the new destination. The normal UI path needs neither a command-status model nor an optimistic update. For example, dragging the seek thumb can have its own input preview. Only a playback sample changes the playhead the app presents as observed. [Playback contract](../../include/musikcore/playback.h) · [Local implementation](../../src/musikcore/api-impl/sdk/playback.cpp)

### C, C++ and Rust use

The C host calls `mc_context_configure_playback_destination(context, selected_mode, NULL)` in the settings handler. Once the common playback status is Ready, its Next button calls the existing `mc_playback_control(playback, MC_PLAYBACK_NEXT)`. Its library row action calls `mc_playback_play_result(playback, tracks, row)`. Each handler can surface an immediate error directly.

```cpp
/* the app obtains this handle once and retains it across mode changes. */
auto playback = context.GetPlayback();

/* settings handler */
auto configured = context.ConfigurePlaybackDestination(selectedMode);

/* next-button handler, enabled when playback is ready */
auto sent = playback.Control(MC_PLAYBACK_NEXT);

/* library row activation */
auto played = playback.Play(searchResult, selectedRow);
```

Handle the status returned by each independent UI action. The same state and queue callbacks cause repaint in either mode. `Context::Dispatch()` continues to run on the UI thread in response to host wakeups. The existing C++ `Playback` and public C header suffice in WTL. In the sibling Rust egui application, its library controller already owns a `RemoteSession`, attaches the library to its context, and drives dispatch. Its safe binding adds a mode selector and maps ordinary playback return codes to `Result<()>`. The egui settings handler chooses `Local` or `Remote`. The Next button can continue calling `playback.control(PlaybackCommand::Next)` without matching on mode or allocating a callback. [Rust library](https://github.com/clangen/musikcore-bindings/blob/main/rust/egui/src/library.rs) · [Rust playback binding](https://github.com/clangen/musikcore-bindings/blob/main/rust/bindings/src/playback.rs) · [WTL controller](https://github.com/clangen/musikcore-bindings/blob/main/cpp/wtl/window.cpp)

### Engine and provider boundary

Place the route selection at the existing application playback boundary. Context-issued handles reference the context selection. Provider-issued handles from `with_playback_async` stay pinned to the host engine and continue to execute synchronously on its owner thread. Existing provider `control_async` schedules work from provider worker threads onto that owner. It has a different caller and lifetime from the application control API. Preserve its contract. The server can thus continue to capture state and apply guarded actions with local APIs even when the host UI is controlling another server. Do not resolve provider handles through `mc_context_get_playback()` or require a new provider handle type. [Host service](../../include/musikcore/plugin/playback-remote.h) · [MPRIS conditional actions](../../src/plugins/mpris/playback.cpp) · [Server dispatch](../../src/plugins/server/WebSocketServer.cpp)

## Observation, reads and the wire protocol

Playback state, current-track metadata and queue reads use the latest observed state without waiting for the network. An application that needs to enable or disable controls initializes an `mc_playback_status` with `MC_PLAYBACK_STATUS_DEFAULT` and calls `mc_playback_get_status()`. The struct reports the selected destination, availability and result. A connecting player returns `MC_ERROR_BUSY` for commands. An unavailable player returns the reason in its status. Subscribers to `MC_PLAYBACK_CHANGED_TARGET` receive an initial notification and another when the destination or availability changes. [Playback API](../../include/musikcore/playback.h)

Use the same authenticated WebSocket that carries typed library queries. The server already provides `get_playback_overview`, `playback_overview_changed`, `play_queue_changed`, `play_tracks`, `pause_or_resume`, `stop`, `next`, `previous`, seek, volume and mode toggles. Android already consumes the overview and reconciles playhead estimates. The native client currently handles authentication, keepalive and library-query replies. Its new private send path needs only the selected generation, typed command and bounded handoff. `RawWebSocketClient::Send()` returns void today. Surface definite local send errors when available. Retain required input before returning, including immutable track IDs for a queued serialization. Release it on send or discard. Command sends require no pending-response table or offline replay queue. [Android remote](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/playback/impl/remote/RemotePlaybackService.kt) · [Native client](../../src/musikcore/net/WebSocketClient.cpp) · [Raw send](../../src/musikcore/net/RawWebSocketClient.cpp) · [Server protocol](../../src/plugins/server/Constants.h)

- **Authentication and framing.** Match authentication to the outstanding request and require the positive authenticated response and valid environment. Separate request replies from broadcasts by message type, name, socket generation and, for reads, request ID. Broadcast IDs cannot satisfy a waiting read. Correct the server's `Broadcast()` loop, which currently visits every open connection. Check `authenticated` for each recipient at send time, including queue notifications, and continue after a single stale connection. Keep malformed input recoverable and diagnostics free of credentials.
- **Commands and authority.** Preserve the existing Android-compatible envelope, command IDs and reply format. Add explicit pause/resume so callers need no read-then-toggle race. Dispatch fixed/proportional seek steps through the existing server engine semantics. Handle correlated negative replies as diagnostics and a reason to refresh, without treating a positive reply as a state sample. Keep any receipt processing internal. If a server action causes no broadcast, one coalesced overview refresh can reconcile observed state after a burst. Correlate read replies and bound their deadlines separately from keepalive. No per-command response timer or public completion is required.
- **Capture order.** Capture playback state, queue position and display metadata together on the playback owner. A complete broadcast supersedes an outstanding overview request. Ignore its eventual reply by request ID. Queue invalidations trigger a coalesced refresh.
- **Position.** Anchor each accepted sample to client monotonic receive time. Estimate forward only while Playing and clamp to known duration. Reanchor after seek, pause/resume, stop and track/occurrence changes, including duplicate IDs. Request one corrective overview when a playing sample ages, initially around five seconds, following the Android implementation. Stop timers after disconnect, switch or last observer. Guard read responses by generation. A failed or expired correction marks state unavailable and stops extrapolation. A raw `get_current_time` reply with only track ID cannot distinguish a repeated occurrence or prior seek.
- **Authentication.** Protocol 23 adds a mandatory `library_uuid` to the authenticated server environment. The native client rejects missing or malformed UUIDs before opening a library. See [ADR-0018](../adr/0018-playback-session-identity.md).

[Server capture, broadcast and response paths](../../src/plugins/server/WebSocketServer.cpp) · [Existing Android version handling](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/websocket/WebSocketService.kt)

### Version 22 wire contract

- Overviews report `playback_state`, `stream_state`, `has_replay_gain`, `current_queue_index`, `queue_version` and `queue_uses_server_library`. A display-only track has ID zero.
- Send named transport requests. Use `pause` and `resume` for explicit state changes and `seek_relative` with a signed `fraction` for proportional seeks. Playback failures report `error_code`.
- `query_play_queue_track_ids` returns numeric IDs in `data`. Both `query_tracks` and `query_play_queue_tracks` accept a `fields` array for projected metadata. Queue reads accept an optional `queue_version`.
- `move_queue_entry` and `remove_queue_entry` require the version. `play_at_index` accepts it optionally. `clear_queue` clears the current queue.
- `add_queue_tracks` accepts `position` values `start`, `after_current` and `end` (default). `replace_queue_tracks` accepts an optional `current_queue_index` to identify the current occurrence among duplicates. Otherwise the first matching track wins. `play_tracks` starts playback.

## Queue and library actions

Keep the queue snapshot/occurrence as the unit passed to `PlayQueueEntry()`, `Move()` and `Remove()`. Extend the remote wire path to support current local semantics for play now/next, append/prepend, replace, hot-swap, clear, shuffle and retained row after Stop. Both backends can reject a visibly stale action at submission. The remote server also validates its expected row version in the **same playback-owner turn** as the edit. A rejection learned there leaves the server queue unmodified and causes the client to reload current rows. It cannot retroactively change the return value of the user's click.

A queue view belongs to a selection generation and an ordered-row version. A row argument is a zero-based occurrence, so repeated track IDs remain distinguishable. Position-only changes preserve row identity. Inserting, moving, shuffling or replacing rows invalidates the previous version. The server sends the engine’s snapshot version, available through `mc_play_queue_get_revision()`. It compares the client’s version with a fresh snapshot before applying a positional edit. The client scopes the token to its current authenticated connection. Return total, current/retained row and shuffle together with that token. Queue pages carry the token and explicit offset/length. Materialized data remains readable after a switch. Fresh reads or actions against a stale view return `MC_ERROR_STALE_SNAPSHOT` when the mismatch is known. Never retry by row or track ID. Legacy `play_at_index` and device-keyed `snapshot_play_queue` cannot guarantee this. Preserve their Android behavior independently. [Local queue contracts](../../include/musikcore/playback.h) · [Queue versions](../../src/musikcore/api-impl/sdk/playback.cpp) · [Server queue and paging](../../src/plugins/server/WebSocketServer.cpp) · [Device snapshot cache](../../src/plugins/server/Snapshots.h)

**Data queries.** Keep `mc_playback_get_queue()` and synchronous ID/track access on a materialized owned queue. Local can capture it immediately. The SDK can prefetch a remote queue's ordered IDs off-thread on initial observation and queue change, publish a completed version atomically and notify the common queue observer. Only publish rows that all belong to the same version. Before the first materialization, return `MC_ERROR_BUSY` from the cache read and deliver a queue change when data is ready. While refreshing, retain last loaded rows for display and guard all actions by their origin/version. Fetch once per changed version, in bounded pages when needed, and coalesce changes during an in-flight read. Do not fetch metadata for a whole library on every transport event. If large-queue measurements make full ID prefetch impractical, add a targeted shared async queue read for the requesting view before enabling that mode. The full-ID local API must never return partial arrays as if complete.

Use the established `mc_track_list_read_async()` paging path for accessible library origins. A server's own queue may refer to a third library whose IDs cannot be resolved by the controller. Use display-only metadata from the server for that queue, and add a common async queue-page read if needed for those rows. Current-track display metadata can be available even when an actionable `mc_track_ref` or full origin-bound track result is unavailable. Return `MC_ERROR_NOT_FOUND` for such a reference. Do not manufacture a track from the client's currently browsed library. Data queries that need a payload retain the normal context request ID, cancellation, timeout and exactly-one terminal callback, in both modes. Accepted reads retain inputs, rejected reads have no callback, and late results never replace data for a newer destination. These rules concern reads. Pressing Play or Next does not allocate an application request. [Library paging](../../include/musikcore/library.h) · [Dispatcher contract](../adr/0002-host-dispatch-and-request-lifetime.md)

**Play from the browser.** A result retains its `Library`. In Local mode the queue retains its source independently of browsing. In Remote mode require the same session and library as the destination. A reconnect to the same database keeps the result usable. Capture the live socket version once and send the command only on that connection. See [ADR-0019](../adr/0019-remote-library-reconnection.md). Reuse `play_tracks` with the original ordered server IDs and index. Preserve duplicates. Validate count, frame budget and start row before queue mutation. Never silently truncate a result or partially install a queue. While the host UI controls a server, the embedded server takes new tracks from its local library. An explicit Play can replace a queue from another library. Queue inserts preserve the existing rows and reject incompatible track origins. Keep the UI showing the actual observed queue. [Result ownership](../../src/musikcore/api-impl/sdk/library-handles.h) · [Library view](../../src/musikcore/library/Library.h) · [Engine validation](../../src/musikcore/audio/PlaybackQueue.cpp)

## Delivery and acceptance

### Implementation checklist

- [x] Select the playback destination through the context. Existing application handles and subscriptions follow it, and provider handles stay attached to their local engine.
- [x] Implement the authenticated server playback protocol, playback commands, overview broadcasts and version-checked queue operations.
- [x] Implement the native remote player using the same playback interface. Reconnect by reading fresh state and avoid replaying a command whose outcome is unknown.
- [x] Publish immutable queue snapshots with guarded positional edits. A library-backed list carries IDs. A display-only list carries its size and a reader for metadata by position.
- [x] Support both streaming to the client and controlling the server. Verify the real server plugin path and record a separate two-process macOS run.
- [x] Expose the destination in the TUI remote connection popup, persist the selection, and export the experimental C API with header-only C++ wrappers.

### Acceptance

- [x] Recover from a malformed overview while paused. The transport test withholds the corrective reply until the SDK reports the snapshot unavailable, then verifies recovery on the same connection with the same queue entries.
- [x] Pass the TUI remote playback scenario through selection, persisted restart, queue edit and disconnect on macOS.
- [x] Exercise competing edits from two authenticated controllers in
  `musikcore.integration.api.remote_audio`. Both move the same queue occurrence
  at the same revision. One succeeds and the other gets `MC_ERROR_STALE_SNAPSHOT`.
  Both receive a queue change and agree on the new revision and current row.
- [x] Switch back to local playback while authentication is pending in
  `musikcore.integration.api.playback_mode_transport`. Completing authentication
  leaves the existing handle on the local engine. The same test shuts down
  with a queue metadata reply withheld and checks for one cancellation, no
  partial page and no second callback after the reply is released.
- [x] Count playback requests in `musikcore.integration.api.playback_traffic`.
  The loopback server sees the initial overview, no extra reads while paused
  or stopped, and one correction when a playing sample reaches five seconds.
  Further ticks leave that request outstanding without sending duplicates.
  The test advances the playback clock and supplies keepalive ticks explicitly.
- [x] Exercise installed C and C++ controllers in separate processes from
  the real server in `musikcore.integration.api.installed_sdk`. The C client
  selects remote playback and changes volume. After it exits, the C++ client
  observes the change, plays a search result, stops and clears the queue.
  The host checks the active track, queue, volume and final stopped state.
- [ ] Run the expanded checks on Linux, FreeBSD and Windows and repeat the
  installed consumer check against the final SDK. Include the server, Null
  Output and FFmpeg decoder plugins to run the separate-process scenario.
  The [earlier platform run](https://github.com/clangen/musikcube/actions/runs/50538713293)
  passed the previous tests at `ca7dfd223`. The expanded checks passed on macOS arm64.

Android version gating is tracked in its [separate LLD](android-remote-playback-lld.md).

### Implementation and verification

The experimental SDK names the ordered selection `TrackList` in C++ and
`mc_track_list` in C. Consumers of the previous `TrackResult` type must
update their type and function names and rebuild. The C++ paging helper is
`TrackListWindow` in `musikcore/track-list-window.hpp`.

`mc_library_save_playlist_from_tracks_async()` saves an ordered selection as
a playlist. `mc_library_append_tracks_to_playlist_async()` adds the selection
to an existing playlist. Both check that the tracks belong to the destination
library before writing, even when two libraries use the same numeric IDs.
Applications submit the tracks directly. The server plugin uses its library
service’s `get_track_id()` and `get_track_ids()` callbacks when it
needs IDs for the wire. A track from another library still has display
metadata. Its now-playing ID is zero and requests for its queue’s IDs fail.

The context selects an `IPlaybackService`. The local engine and the remote
player implement it directly. The SDK validates inputs and publishes changes
on the application dispatcher. Plugins receive an engine-bound handle.
Physical device reload belongs to `mc_output_reload()`.

A previous macOS Release run passed all 266 tests then registered. The loopback and TUI tests
exercise the following paths:

- `musikcore.integration.api.controller_selection` connects two loopback servers
  and switches destinations with the first overview outstanding. It checks that an explicit server choice survives browser changes and a
  disconnect on the other connection.
- `musikcore.integration.api.production.playback_commands` checks that moving
  between adjacent copies of the same song notifies a queue observer.
- `musikcore.integration.api.playback_mode_transport` checks delayed and
  reordered observations, a 10,001-entry queue, stale edits and reconnect
  after an admitted command, and a withheld metadata reply across deselection.
- `musikcore.integration.api.remote_audio` uses the real server plugin. It
  exercises authenticated broadcasts, commands, metadata from another
  library, playlist writes with colliding IDs, now-playing metadata after queue
  replacement and switching a retained handle back to the local engine.
- `musikcube.ui.playback-mode` checks that selecting an unconfigured server
  restores the checkbox, reports the problem and leaves the TUI responsive.
  `musikcube.ui.playback_mode.remote` removes a selected track using the same
  shortcut on the local player and a loopback server. The server verifies the
  index and captured queue version and counts one removal and one mute. The
  terminal shows the loss of the socket, the server’s new volume on reconnect,
  and the local player's original volume after switching back.
  The TUI saves each successful destination change in its application profile.
  The scenario relaunches the TUI with that profile in each mode and checks
  the active player before the user changes any settings.

A separate manual macOS run used a controller process with only the library
service and a server process with its own output. Both observed the same track,
volume change and stop.

The playback owner retains one immutable list of IDs per queue version. In
a macOS Release measurement of the 100 SDK captures needed to serve a
100,000-entry queue in pages of 1,000, the median for the complete capture loop fell from
1,199 µs to 18 µs over seven versions. Each timing includes the first capture
after replacement. The controller also shares the ordered IDs across snapshots
and cursor changes. For 10,001 entries, each additional capture avoids copying
80,008 bytes. Earlier captures preserve their own cursor.

A separate macOS loopback measurement timed the first overview from a scripted
server through publication of all 100,000 seven-digit IDs by the SDK. The table
shows medians over three runs and the JSON payload bytes for queue and overview
messages. It excludes authentication, WebSocket framing, TLS and database access.

| Queue changes during transfer | Queue pages requested | Request bytes | Response bytes | Time to complete snapshot |
| --- | ---: | ---: | ---: | ---: |
| None | 100 | 21,658 | 813,884 | 20.79 ms |
| Three immediate replacements | 103 | 22,294 | 815,468 | 19.07 ms |
| Three replacements halfway through successive transfers | 253 | 54,667 | 2,035,834 | 44.39 ms |

Each page waits for its predecessor, so network round-trip time matters for
large queues. The loopback figures measure local processing and transfer.
Native Linux, FreeBSD and Windows acceptance remains open.

## Review and scope

First prove ordinary controls, now playing and same-origin play-result in both modes. Complete the queue parity gate before enabling Remote as a generally available UI setting. Keep the experimental ABI version fixed. Document the broadened meaning of immediate success, cached remote queue availability and provider-local handle binding in the installed headers. Review queue materialization cost, correction cadence and whether any consumer needs a specific additional data read. Per-command execution tracking belongs to a future design only if a real consumer needs it. Remote output administration, unrelated-library transfers, URI player control, automatic queue handoff and multiroom synchronization are separate product decisions. Record accepted architectural tradeoffs in an ADR when the applicable implementation section completes.


## Queue SDK contract follow-up

A display-only queue stores a logical size and a metadata page reader. `mc_play_queue_get_count()` counts all entries. `mc_play_queue_get_ids()` returns null and an ID count of zero when no usable IDs exist. Indexed metadata and positional edits still use the logical size. Remote commands carrying more than 100,000 track IDs return `MC_ERROR_REQUEST_TOO_LARGE`. The C++ explicit-server destination overload takes the server library alone. These contracts are exercised by `musikcore.integration.api.playback_mode_transport` and `musikcore.integration.api.controller_selection`.

Android compatibility and acceptance are tracked in the [Android remote playback LLD](android-remote-playback-lld.md).
