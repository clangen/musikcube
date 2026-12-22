# Mixed-library play queue

**Prototype for the experimental 0.3 SDK.** The local player can queue
tracks from several local and remote libraries. Each row retains its source.
[ADR-0013](../adr/0013-playback-session-identity.md) explains how the
queue and playback service identify tracks through edits and restarts.

## Try it

1. Use local playback. Queue a track from library A, append a track from B,
   then append the first track again. Move one of the repeated rows.
2. Play the queue. Switch browsing tabs and check that playback, metadata
   and the highlighted row still follow the order you chose.
3. Quit with session saving enabled. Reopen only A. The B row should say
   **Unavailable**. Start the row before it and listen for the skip.
4. Move B's row, then let B connect in the background while viewing A.
   Its details should appear in its new position. Playback should continue
   without jumping back.

Build clients and the core together. Use `mc_track_list_copy_rows` or
`TrackList::CopyRows` to copy a selection in display order. A mixed
queue has no bulk ID array. Keep older clients on their matching SDK.

Consider a queue with three rows. A and B both have a track numbered 42.

| Row | Library | Track ID | What must happen |
| --- | --- | --- | --- |
| 0 | A, local | 42 | Start A's track and show its title. |
| 1 | B, remote | 42 | Stream B next. Closing its tab keeps the session alive while in use. |
| 2 | A, local | 42 | Play A again. Removing row 0 must leave this occurrence intact. |

**Success means all three play in order on one device.** While B plays,
its artwork, rating, playback history and stream come from B. Browsing A
changes none of them. A delayed response for row 0 cannot become row 2.

[Decisions](#scope-and-decisions-to-review) · [Ownership](#track-and-queue-identity) ·
[SDK](#public-contract) · [Playback](#metadata-audio-and-failure-handling) ·
[Restore](#save-and-restore) · [Clients](#remote-controllers-and-applications) ·
[Delivery and tests](#delivery-sequence-and-acceptance)

## Scope and decisions to review

**Recommendation.** Settle row identity, error behavior and selection before
the ABI freeze. Reuse the existing track reference. Add one operation to
select rows without losing their libraries. Opaque handles let us keep
binary layouts, but several clients assume one library per list. Migrate
them before enabling mixed insertion.

| Proposed choice | User-visible consequence |
| --- | --- |
| Mix sources on the local player. Keep [destination selection](../adr/0010-playback-destination.md) independent. | You can append from any eligible tab without transferring the queue or interrupting playback. A remote controller can still submit only tracks belonging to its destination. |
| Keep manual and smart playlists tied to one library. | Saving a mixed selection fails as a whole. Selecting only B rows lets you save to B when permitted. |
| Keep unavailable rows in place and skip them during playback. | If B is offline, playback goes from row 0 straight to row 2. Row 1 becomes playable again when B returns. |
| Restore the queue immediately, then resolve each library independently. | Available tracks can play while other rows show “Unavailable”. Fetch display details from the library when it connects. |
| Expose a mixed server queue as display-only to other devices. | A phone can play, move or remove rows. It loses library actions on every row, including those from the server itself. |

Restoring every position up front lets users edit the queue while a server
is offline. Per-row remote identity needs a protocol and authorization design.
Existing device handoff stays available for compatible queues.
Combined search, cross-library playlists, new source types and global
sorting are outside scope. No database schema change is planned.

## Track and queue identity

Each track belongs to a **library**. The **destination** is
the player receiving commands. An **occurrence** is one copy of a track
in the queue. Rows 0 and 2 above share a track but are separate occurrences.

| Lifetime | Identity | Use |
| --- | --- | --- |
| Live track | Retained library handle and numeric ID | Use [SameLibrary](../../src/musikcore/library/Library.h) for compatibility, including aliases. Preserve the exact handle for lookups. Never compare a path, URI, name or UUID in place of the live check. |
| Queue occurrence | One entry in the player's ordered sequence | Preserve distinct duplicates through edits and shuffle. An index is valid only in its captured revision. |
| Public action | Snapshot owner, destination, connection, queue revision and position | Keep [snapshot validation](../../src/musikcore/api-impl/sdk/play-queue.h). Reject stale actions before mutation. |
| Stream | Private ID for each start or prepared successor | Match transport events and delayed work to a particular playback of a row. |
| Saved row | Database UUID and track ID, plus its place in the ordered file | Resolve only against explicitly available libraries. The saved index distinguishes duplicates. |

### Who keeps a remote connection open?

The queue retains a library handle for each resolved row. [Destroying a remote session](../../src/musikcore/api-impl/sdk/remote-session.cpp)
disconnects every handle from that session. Preserve that public contract. Closing a tab and
explicitly disconnecting need separate paths.

In clients that own sessions, keep connections at application scope. For
example, split `close_tab` from profile deletion in egui's
`rust/egui/src/library/connections.rs`. Retain a session while a tab,
selected destination, current stream or queue uses it. Reuse it on reopen.
Test closing B while controlling another destination. A context following
the remote destination cannot infer the local queue's needs from its
current snapshot. When a client cannot observe last use, keep the session
visible in connection management until explicit disconnect or
shutdown. Do not create another engine to track it.

Explicit disconnect always wins. Destroying the session leaves rows
unavailable until removed. Reopening through a new session never claims
them, even if the UUID matches.

### Storage and ownership

[PlaybackQueue](../../src/musikcore/audio/PlaybackQueue.h) keeps each track
with its library. [TrackListData](../../src/musikcore/library/TrackListData.h)
stores track IDs and library pointers in parallel arrays so callers can
still read the IDs as a contiguous block. A list of 100,000 tracks uses
about 1.5 MiB for these pointers on Windows x64.

- Give each queue entry a track ID and private occurrence token. A restored
  row holds its saved database UUID until it can retain a live library handle. Only
  rows awaiting initial resolution may bind by UUID. Move each entry as
  a unit. Keep the shuffle permutation in sync with the entries. Each insert, including a
  repeated selection, creates fresh occurrences. A replacement rebinds any
  continuing playback explicitly.
- Copy the ID and library together, including repeated tracks. An unresolved
  row has a null library. An empty query result retains its library for
  playlist writes and playback commands, but has no track at index zero.
  Display-only pages have neither IDs nor libraries.
- `LibraryAt(index)` returns the exact handle for a row. `IsMixedLibrary()`
  checks whether the IDs come from different libraries or any library is
  unresolved. Two handles to the same library can share track IDs and
  still have separate filters and caches.
- Commit a complete edit and publish one revision. Allocate storage
  before mutating. Keep the cached immutable list through position-only
  updates. Keep occurrence tokens out of ordinary query results. Release retired storage
  and detach observers after unlocking. A snapshot, in-flight request or
  playing stream can retain its own references.
- Observe connection and indexer changes once per distinct service. Count
  active playback and pending restore among the owners. Subscribe before
  sampling state to avoid missing a change. Run notifications on the
  playback dispatcher, ignore old generations and unsubscribe on final
  release or shutdown. Avoid a global registry and per-row subscriptions.

Measure first. If retained handles dominate memory or edit cost, compare a
source table with a 32-bit index per row (about 0.4 MB for 100,000 indices).
It saves repeated references but requires remapping when handles disappear.
Account for queue entries, shuffle, outstanding snapshots and allocator
overhead separately. Do not introduce a second lock for source lookup.

## Public contract

[library.h](../../include/musikcore/library.h) exposes the library for each
track reference. Use it whenever a command needs a library. Keep opaque
types, event layouts, function signatures and numeric result codes intact.
Coordinate the experimental SDK and all consumers together. Old callers
using row zero for an entire list can silently act on the wrong database.

| Operation | Proposed behavior |
| --- | --- |
| Get queue, count, revision, current and retained indices, same entries | Count includes unavailable and repeated rows. Advance the revision for edits and mixed-queue availability changes. A position change alone leaves it intact. |
| Get queue tracks, read by range, get a reference | Preserve order. Resolve each accessible reference against that row's library. Unresolved and display-only rows return `MC_ERROR_NOT_FOUND` for a reference. The reference retains its library after the tab or snapshot closes. |
| `mc_play_queue_get_ids` | Return a borrowed array only if every row shares one live ID namespace. An outage does not change the captured array. Otherwise return NULL and count zero. Use queue count for length. Never return a subset. |
| List and page ID accessors | A nonzero ID is meaningful only within that row's library. Keep the requested ID for missing tracks in a resolved library. Return zero for unresolved, display-only or invalid rows. |
| Play now or play result | Validate the requested start and complete input before replacing the queue. Start the exact chosen occurrence. Keep the existing asynchronous start semantics. |
| Append, prepend, play next, use one track | Validate all new rows. Preserve duplicates and block order. Play Next inserts after the current row or appends when there is none. Empty insertion is a no-op. |
| Replace without starting, hot swap | A stopped queue can adopt any valid list. During playback, preserve the active library and allow the current stream to continue outside the queue as described below. |
| Play, move or remove by snapshot, clear and shuffle | Keep using positions and revisions. Recompute the prepared successor when its identity changes. Skipping a row never removes or reorders it. |
| Save or append to a playlist | Validate every row against the target library before sending work. Reject mixed or foreign selections atomically. Leave the playlist and its notifications unchanged. |

### Replacing the queue while audio continues

The [managed runtime test](../../tests/integration/musikcore/managed-runtime.cpp)
loads a different track from A while A's original track keeps playing.
The stream can therefore outlive its row. Preserve this behavior for both
replace and hot swap.

- Accept any valid local replacement, including an empty list or a list
  drawn entirely from B. Keep the pending or active track tied to A.
  Equal numeric IDs from different libraries never match.
- For hot swap, validate the hint first. Use it only if the library and ID
  match, then fall back to the first exact match. Replace uses the first
  exact match. Rebind without changing position in the audio stream.
- If the replacement has no match, let the original stream
  continue independently. Both queue indices are `SIZE_MAX`. Next starts
  at the first playable row and Previous has no prior row. Keep reporting the
  original current track. Do not resume that stream from the new queue
  after restart. Test the same case during pending metadata lookup.
- Explicit Play Now can stop and replace the current stream. Changing the
  browsing tab or switching which destination the UI controls never stops
  already accepted playback or prefetch on the previous destination.

### Copying rows with their libraries

Use `mc_track_list_copy_rows` to copy a selection in one call.
A user selects rows 2, 1 and 2. Rebuilding a list from IDs alone gives
three copies of 42. Selecting from the retained result preserves A, B, A.

```c
MC_API mc_result MC_CALL mc_track_list_copy_rows(
    const mc_track_list *source, const size_t *indices, size_t count,
    mc_track_list **out_tracks);
```

Make it synchronous, thread-safe, independent of a context and free of I/O.
Require a valid source, empty output slot, indices and a positive count.
Copy in supplied order, preserving duplicates. Return an owned selection
released with `mc_track_list_destroy`. It carries no playlist occurrence
IDs, album boundaries or cached sort claims. Return `MC_ERROR_INVALID_ARGUMENT`
for zero count, invalid pointers or overflowing counts. Return
`MC_ERROR_NOT_FOUND` for invalid positions, unresolved or display-only rows.
Publish nothing on failure. A selection from a snapshot
does not authorize editing a newer queue. Compare snapshots before acting on
live UI selections. An empty selection must never implicitly clear a
playlist. Callers that intend to clear one can still construct an empty
list for a specific library.

Review this export before freeze. Issuing a command per reference loses
atomic block insertion and can reverse Play Next. A builder accepting
arbitrary references would also need to reconcile unrelated contexts.
Selecting within one list covers the current callers with a smaller API.
Keep `mc_library_make_track_list` for known single-library IDs. Add matching
C++, Rust and .NET helpers. Update the export inventory, measured baseline,
installed headers and migration guide together. No new plugin table field,
public library number, event payload, ABI version bump or wire field is proposed.

### Validate at the destination

Audit [useTrackList and WithService](../../src/musikcore/api-impl/sdk/playback.cpp),
[local admission](../../src/musikcore/audio/LocalPlaybackService.cpp) and
[remote admission](../../src/musikcore/net/RemotePlaybackService.cpp).
Capture the destination generation before dispatch. On the dispatcher check
context eligibility for every distinct library and revalidate the destination,
session, availability, range and operation before changing queue, observers,
prepared audio or pending restore. Never infer a library from the browsing tab.

| Condition | Result and effect |
| --- | --- |
| Foreign context or invalid argument | `MC_ERROR_INVALID_ARGUMENT`. Apply [context eligibility](../../src/musikcore/api-impl/sdk/context.cpp) to every library. |
| Stale snapshot, changed destination or stale remote command | `MC_ERROR_STALE_SNAPSHOT`. Reject before touching a new session. |
| Local read-only library without a playback service | Queries still work. Playback returns `MC_ERROR_UNSUPPORTED`. |
| Display-only selection, invalid row or inaccessible library for a new local start or insertion | `MC_ERROR_NOT_FOUND`. No partial insertion or change to the current stream. |
| Track-bearing remote command | Require the destination's live session. Preserve stale-session and request-size errors. Reject mixed input with `MC_ERROR_LIBRARY_MISMATCH` before serialization. |
| Mixed or wrong-library playlist write | Keep [writePlaylistTracks](../../src/musikcore/api-impl/sdk/library.cpp) behavior, `MC_ERROR_NOT_FOUND`, request ID zero, no callback or writes. Never pass the raw IDs to a different target. |

Check structural freshness separately from source availability in
`IsCurrent`, `ValidateIndex`, `TrackIdAt` and `Insert`. If B is offline,
moving or deleting B, appending A or playing an existing A row must still
work. Validate all incoming libraries for new lists. Clear and Stop are
always available locally. Preserve no-op inserts for valid empty inputs.

## Metadata, audio and failure handling

### Read one visible range

[ReadPage](../../src/musikcore/api-impl/sdk/library-track-reads.cpp) handles
SDK and plugin reads. A single handle takes the direct path. For a mixed
range, apply the caller's limits once, group the requested positions by
library handle and run the typed reads on their own dispatchers. Page within each backend's limits. Bound outstanding work,
preserve field order, multivalues, gain and total count, and scatter results
back into original slots. Map by position, including repeated IDs. Never zip
a shortened response against later positions.

Use one public request and the existing callback dispatcher. Validate all
participating libraries against the caller's context. Propagate owner shutdown
to child reads. Before acceptance, fail with request ID zero and no callback.
After acceptance, complete once under the existing cancellation and shutdown
rules, even if a later child fails to submit. Cancel remaining work on a
terminal error. Ignore late replies and keep storage alive until children
finish. Never wait under a queue lock or block unrelated playback or reads.

An unresolved row occupies its original slot with no fields or gain.
Skip it when grouping reads. A page made entirely of unresolved rows
completes without contacting a library. The client supplies the localized
“Unavailable” label. Never use that label as a track title.

[The result contract](../../tests/integration/api/result-contracts.cpp)
distinguishes a missing track from a real empty title. Preserve the
requested ID with absent fields and no gain. Do the same for identified
rows known to be offline when reading a mixed range. Use the library's connection
status to tell them apart. Clarify the conflicting page-ID comment in
the header. Do not cache placeholders. Propagate malformed, cancelled or
interrupted requests and other query errors. Never retry automatically.

**Refresh visible pages when availability changes.** When a saved library
resolves or a mixed queue's availability changes, advance the revision
once for all affected rows and publish a
queue-change notification. This also refreshes remote overviews. A delayed
edit can now be stale even if order is unchanged. Keep position-only updates
cheap and preserve single-source reconnect behavior. A UUID replacement and
its removals form one change. Invalidate affected pages and ignore stale
completions even if the ID array is identical. Exercise this while stopped
with no tab or row change.

### Start and advance

Two tracks can share a URI and still have different gain settings. A delayed
event for the first track must never change the second track's state.
[GaplessTransport](../../src/musikcore/audio/GaplessTransport.cpp) and
[CrossfadeTransport](../../src/musikcore/audio/CrossfadeTransport.cpp)
each own the IDs of their active and prepared streams. Each start or
preparation returns a fresh [StreamId](../../src/musikcore/audio/StreamId.h).
An automatic handoff keeps the prepared ID.
[ITransport](../../src/musikcore/audio/ITransport.h)
declares the operations and the events that carry these IDs.

1. Capture the queue occurrence, library and track ID before loading metadata.
   Check the request is still current when the result arrives. A move can
   change the position. A removed row can only continue playing under the
   replacement rules above. Once the transport returns a stream ID, use it
   to ignore late events and delayed play counts from earlier streams.
2. After an edit, compare the next playable occurrence with the one
   already prepared. If it changed, call `CancelNextTrack()` before
   returning. The transport checks the stream ID while holding its
   player lock. If the worker already switched players, promote the
   prepared stream. Otherwise the old player cannot become audible.
   Cover reload, seek, pause, stop and fade tails. Keep real-time callbacks
   free of I/O, allocation and new locks.
3. Commit current position, track and library together on confirmation.
   Use the same captured identity for current-track metadata, artwork,
   ReplayGain, play counts, Last.fm and delayed notifications. Scope cache
   hits and change detection to the library too. Never credit an earlier
   row's delayed play count to a later occurrence with the same ID.

### Find the next playable row

**Skip unavailable rows without changing the queue.** If B is offline,
prepare the second A while the first A is playing. When B comes back,
refresh its row. Never interrupt a track to go back for one we skipped.

Use the same search for gapless playback, crossfade, Next and Previous.
Walk the current order, including shuffle, in the requested direction.
Skip unresolved or disconnected sources immediately, without waiting for
login or sending a metadata request. A track whose title has yet to load
can still play if its library is available.

- **Repeat off** ends the search at the queue boundary.
- **Repeat queue** permits one wrap. If only the current row can play,
  it can repeat.
- **Repeat track** repeats the current row while playable. If it becomes
  unavailable, continue forward. Manual Next and Previous still leave
  the current row.

Visit each occurrence at most once per search. A missing track or a failed
open during automatic advance consumes that candidate. Continue from it
without resetting the search on each callback. A playback device failure
affects the whole player and ends the search. Stop, replacement or a new
playback choice cancels outstanding work. Recheck the target after edits.
Count plays and publish a current row only for the track actually started.

### When a source goes offline

| Event | Proposed local behavior |
| --- | --- |
| User explicitly selects an unavailable row | Return `MC_ERROR_NOT_FOUND` and keep the current audio and position. Direct selection targets that exact row. |
| Upcoming source drops or preparation fails | Cancel the prepared player and prepare the next playable row while current audio continues. |
| Active source disconnects during playback | Advance from the interrupted occurrence. If paused, remain paused and do not start another track automatically. |
| No eligible successor | Let current audio finish if possible, then stop. Retain the last played position. Next and Previous with no target leave playback unchanged. A later reconnect alone does not restart stopped audio. |
| Unrelated source disconnects | Invalidate its data only. Keep the current and prepared audio. |
| Same session returns with the same UUID | Refresh affected rows. Permit fresh requests and explicit playback. Never replay an interrupted command. |
| Session authenticates a different database | Retire the old library's rows in one edit. If the playing row was retired, advance from its former position. Never attach old IDs to the replacement. |

After a command has been accepted, report later lookup or decoder failure
through stream state and diagnostics. Clear the failed stream, publish the
resulting state and verify that a later Play works. Update the queue wording
in [ADR-0014](../adr/0014-remote-library-reconnection.md) on approval.

### Save and restore

**Restore every position from the session file before querying any library.**
In the opening example, if only A is available, rows 0 and 2 can play and
row 1 shows “Unavailable”. When B connects, its track details appear in
place. If the user removed row 1 meanwhile, it stays removed.

**What goes on disk?** Save only database UUIDs, ordered track IDs, the
resume index and position in seconds. Keep titles, artists, artwork and
other display metadata out of `playback-session.json`. Never save endpoints,
credentials or live handles. Version 2 stores a UUID table and ordered
`[sourceIndex, trackId]` pairs for every queue, including a single library.
Discard unversioned prototype sessions.

1. **Install once.** Validate the format, UUID table, indices, positive IDs
   and finite nonnegative position. Create all occurrences in saved order
   and publish the queue. Allow moves, removals and inserts immediately.
   A row without a library cannot play or participate in a playlist write.
2. **Resolve each library independently.** When a configured library or
   [remote session](../../src/musikcore/api-impl/sdk/remote-session.cpp)
   connects or reconnects, [the runtime](../../src/musikcore/runtime/ContextManagedServices.cpp)
   checks for matching saved rows on the host dispatcher.
   Never open a saved path or initiate login. Match eligible libraries by UUID,
   including when another tab is selected. Verify local IDs asynchronously
   with [PersistedPlayQueueQuery](../../src/musikcore/library/query/PersistedPlayQueueQuery.cpp).
   Drop only confirmed missing local tracks. Keep remote verification lazy.
   When rows become available, notify queue listeners so they can read
   the updated snapshot and fetch display details for visible rows.
3. **Apply results to surviving occurrences.** Bind only unresolved
   entries for that database UUID. Update them wherever they moved.
   Never reinstall the saved order or overwrite later edits. Clear or
   replacement invalidates outstanding work for the previous queue.
4. **Honor the startup preference.** With automatic resume enabled, start
   searching at the saved occurrence as libraries become available. If
   that row is unavailable and a later row can play, start the later row
   at zero. Only the exact saved occurrence can inherit the seek time.
   Starting another row, Stop or manual removal of the saved row cancels
   pending resume. Other rows still resolve. With automatic resume off,
   resolving a library never starts audio.
5. **Save the edited queue on shutdown.** Include unresolved rows using
   their original UUIDs and IDs. Remap any pending resume to its current
   index. Otherwise preserve the existing active position or use index
   `-1` and zero time for stopped or off-queue playback. Keep the existing
   atomic save and shutdown preferences.

Distinct live services can share a UUID after a database copy. Never
merge them. If the queue includes two incompatible services with the
same UUID, decline persistence and clear stale saved state with a diagnostic.

## Remote controllers and applications

**A player can own a mixed queue even when its controller can only add
server tracks.** For example, a desktop hosting the server can enqueue B
locally. A phone controlling that desktop should see B's title and be able
to remove its row. It must never use B's ID to edit a server track.

### Server and wire boundaries

Use [the existing server protocol](../../src/plugins/server/WebSocketServerPlayback.cpp)
and [remote service](../../src/musikcore/net/RemotePlaybackService.cpp).
No new wire fields are planned.

- For a mixed queue or one with unresolved rows, publish
  `queue_uses_server_library=false` for the
  entire revision. Return ordered, display-only pages, including server
  rows. Count and revision remain usable. Reject both numeric and IDs-only
  requests. Apply the existing display-field allowlist to projected and
  legacy responses. Strip IDs, filenames, source identifiers, credentials
  and locations at serialization. Test requests for non-display fields.
- In [PluginLibraryService](../../src/musikcore/api-impl/plugin/PluginLibraryService.cpp)
  return no IDs from `get_track_ids` unless every row belongs to the plugin's
  library. Keep synchronous reads local. Route asynchronous queue pages
  through the scoped read path. Test a server streaming from itself without
  waiting on its own WebSocket worker. Inspect cancellation during shutdown.
- Validate incoming track lists against the actual remote destination
  before serialization and again at server admission. Preserve the
  100,000-ID limit. Append server tracks to a mixed player without granting
  the controller authority over other libraries. Require a matching revision
  for play, move and remove on mixed queues. Keep legacy unversioned
  `play_at_index` for server-library queues. Document that older controllers
  must upgrade to play a specific mixed row.
  Clear remains a whole-queue command.
- Guard both `RespondWithSnapshotPlayQueue` and
  `RespondWithPlaySnapshotTracks`. Reject foreign or mixed snapshots before
  storing or dispatching. Invalidate a prior snapshot for that device on
  refusal and distinguish refusal from the legacy missing-snapshot path
  that stops and clears the player. A rejected handoff must neither replay
  an older queue nor clear current playback.
- Current-track metadata is separate from queue pages. In the overview and
  `get_current_time`, expose an ID only if the actual playing reference is
  server-local, even when it is off-queue. Foreign tracks use zero and safe
  display fields. Test a transition between two foreign tracks that both
  report zero. Android must correlate time samples with the outstanding
  request and playback occurrence or ignore ambiguous samples. Comparing
  zero to zero cannot establish identity.

### Client migration

A reorder from A42, B42, A42 to A42, A42, B42 changes neither the raw ID
array nor row zero. Test that the highlight, title, artwork and actions
follow the new rows, including when no track is playing. Key presentation
state by snapshot and row. Reuse metadata only by verified library and ID.
Preserve existing visual sort permutations when translating back to queue
positions. Do not add a new queue sorting feature.

| Consumer | Required change and proof |
| --- | --- |
| Native TUI | Audit `NowPlayingLayout`, `TrackListView`, queue overlays and selection actions. Highlight the exact current row, save homogeneous rows only and remove the obsolete cross-tab insertion error. |
| C++ SDK, WTL and Carbon | Audit `track-list-window.hpp`, WTL `results.cpp` and Carbon `TrackResults.mm` and `Drag.mm`. Preserve row references through selection, sorting, dragging and paging. |
| Rust bindings, egui and Ratatui | Keep `scope = None` for mixed Rust lists so `track_id` resolves each reference. Replace egui’s `selection_origin()` assumption in `library/playback.rs` and ID-only reuse in `library/browse.rs`. Audit Ratatui’s `library.rs` cache, `app.rs` selection, Save Queue and playlist edits. |
| .NET bindings and example | Update `PlayQueue`, selection and playlist actions, and the mismatch assertion in `tests/Program.cs`. Test ownership across disposal and cancellation. |
| Plugins and Android | Check remote controls, MPRIS, artwork and scrobbling for raw-ID reuse. Exercise Android display, queue actions and the existing `queueUsesServerLibrary` art and handoff guards. Android local queue mixing is out of scope. |

The desktop clients live in [musikcore-bindings](https://github.com/clangen/musikcore-bindings).
Use a short source label where needed to distinguish identical rows, and
an unavailable indicator with an explanation for disabled actions. No
consumer should treat a missing bulk ID array as an empty queue. Preserve
selection by snapshot position, use the correct row for rating and artwork,
and reject mixed playlist saves before showing a misleading success prompt.

## Delivery sequence and acceptance

Each step should leave the existing single-source behavior tested. Keep
mixed admission disabled until implementation and callers are ready.
Use internal fixtures for mixed data until that point. These are planned
checks. No implementation or release gate is complete for mixed queues.

1. **Baseline and contract.** Confirm the choices above. On approval amend
   ADR-0013 and the affected clauses in ADR-0014. Reconcile the handoff,
   SDK and remote playback designs. Start in `isolated-contexts.cpp` with
   two local databases that both contain ID 42. Demonstrate the current
   rejection and verify the existing queue survives it. Capture memory,
   snapshot time, edit time and first visible page latency for 1,000 and
   100,000 single-library rows. Extend the playback benchmark for missing
   measurements.
2. **Rows and SDK.** Introduce the private representation, selection helper,
   typed reads, ownership and cancellation tests. Exercise overlapping IDs,
   aliases, different filters, missing rows, mixed noncontiguous ranges,
   null outputs, disposal and out-of-order replies. Update headers, C++
   wrappers, bindings, exports and the ABI baseline. Check installed C and
   C++ consumers, `musikcore.abi.layout` and `musikcore.abi.inventory`.
3. **Queue and transport.** Convert edits, metadata, positions, transports,
   fake players, source observers and delayed work. Use explicit test gates
   for a late A response, two libraries sharing a URI with different
   gain, repeated A, removing a prepared row immediately before a transition,
   moving it during lookup, and shutdown during a lookup. Exercise gapless,
   crossfade, shuffle round trips, repeat, prepend, play next and hot swap.
   Verify A → offline B → A in both directions. Hold every library offline
   under repeat queue and assert a bounded search. Drop an active source,
   fail a prepared open and reconnect after the skip. Verify no extra play
   counts, unexpected starts or jumps back to B.
4. **Persistence and remote boundaries.** Test single-library and mixed version 2 files,
   both connection orders, missing and replaced databases, ambiguous UUIDs,
   pending shutdown, callback races, stale remote edits, mixed display pages
   and denial of foreign IDs. Exercise real local and loopback remote audio.
5. **Consumers and enablement.** Migrate both repositories. Replace only
   obsolete mismatch expectations in `tests/integration/api/isolated-contexts.cpp`,
   `tests/integration/musikcore/managed-runtime.cpp` and the .NET tests.
   Update the deferred-restore assertion in `isolated-contexts.cpp` to
   expect a visible unresolved row before opening the matching database.
   Wait for that row's reference to become available, rather than its count.
   Verify detached playback after a cross-library replacement in `cpp-wrapper-playback.cpp`.
   Keep negative tests for foreign playlists, wrong destinations and stale
   sessions. Enable mixed admission with end-to-end tests through the SDK,
   TUI and desktop clients. Run remote server, Android and plugin tests.
   Validate a paired local SDK and bindings checkout before changing pins.
6. **Release check.** Test A → B → A with two local, local/remote and two
   remote libraries, each with overlapping IDs. Include tab closure,
   simultaneous browsing and remote control, restart and disconnection in
   every position. Repeat baseline measurements with alternating libraries,
   many sources and retained snapshots. Confirm page reads scale with the
   visible range, subscriptions with libraries, and no worker or handle leaks.
   Publish bindings before pinning their revision in musikcube. Run
   Linux, Windows and macOS CI against the same SDK. Ship the new exports
   with the core before consumers that require them. The version number
   alone cannot identify a compatible experimental build. Record results
   in the [release checklist](musikcore-c-abi-lld-release.md) before freeze.

### Regression tests to extend

Use the [existing integration harnesses](testing-design.md) and explicit
completion gates. First demonstrate the failure on the old implementation
for each new behavior. Avoid sleeps and synthetic success callbacks.

| Existing test or suite | Required evidence |
| --- | --- |
| `musikcore.abi.result_contracts`, `musikcore.abi.dispatch` | Selection 2,1,2 resolves A,B,A. Interleave a missing ID, a real empty title and a delayed remote reply. Cancel and release the source before completion. No partial callback or lost slot. |
| `musikcore.integration.api.isolated_contexts`, `managed_runtime` | A42 and B42 resolve correctly. Close a tab, destroy a session, replace without an active match, switch destinations and keep unrelated audio. |
| `production.playback_commands`, gapless and crossfade PCM tests | Distinct audio samples prove which source was heard. Check exact transitions, equal URLs with different gain, a late stop, play counts and prepared-row removal at the handoff. |
| `backend_parity`, `isolated_remote_contexts`, `remote_reconnect`, `background_queue_restore` | Hold B disconnected. Verify the full queue appears and A plays. Move or remove B, restart before it connects, then release it. Verify edits survive, no display metadata was saved, and late replies cannot restart playback. Repeat with B as the resume target. |
| `musikcore.abi.remote_query_transport`, `musikcore.integration.server.playback_service` | Read a mixed page across a boundary. Test stale position edits, denied numeric IDs, stale device snapshots, hidden fields and changes between server-only and mixed revisions. |
| `musikcube.ui.queue`, `musikcube.ui.local_daemon`, desktop integration and Android queue tests | Verify same-ID reorder, unavailable state, save refusal, single-library subset save, selection after sort, offline recovery and a late time reply across two zero-ID tracks. |

The shortened names for native API tests use the
`musikcore.integration.api.` prefix. Add a focused fixture where a harness
cannot exercise the boundary. Record which scenarios ran on real devices
or loopback and which used controlled transports.

### Rollback

Revert mixed admission and the matching consumer pin together. Older builds should ignore
version 2 session files. Keep the ABI experimental until consumers, compatibility
checks and platform evidence agree.
