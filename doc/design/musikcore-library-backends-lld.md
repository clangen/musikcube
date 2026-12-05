# Pluggable library backends low-level design and task list

Status — internal prototype in progress on `clangen/4.0.0-library-plugin`.

[Backend HLD](musikcore-library-backends-hld.md) ·
[C ABI task plan](musikcore-c-abi-lld.md) · [Testing design](testing-design.md)

## Prototype scope and dependencies

The first delivery covers track search, ordered track pages and projected metadata,
categories, and artwork. SQLite and musikcube Remote use built-in adapters. Two
configured instances of each adapter can be open concurrently. A loadable read-only
fixture proves the same contract with a subset of operations. The musikcube TUI is the
proposed client for instance selection and capability-driven controls because it
already has SDK-backed library switching and a production UI test driver. Existing SDK
entry points and peer protocols remain compatible during the cutover.

The C ABI
[foundation gate](musikcore-c-abi-lld-foundation.md#core-c-api-foundation-gate) is
closed for native macOS, Linux, and Windows. Its provider dependency still requires
the migrated core API to reach release-candidate quality. Refer to the
[approved provider execution order](musikcore-c-abi-lld-plugins.md#approved-execution-order)
and
[release gates](musikcore-c-abi-lld-release.md#phase-10-migration-cleanup-and-abi-v1-freeze)
for current evidence.

- [x] **LIB-001 — Record prototype authorization.** The maintainer authorized the
  internal library-backend prototype by directing implementation of sections 1 and
  2 on `clangen/4.0.0-library-plugin`. The scope includes typed submission,
  built-in adapters, configured instances, and the private loadable C factory.
  The purpose is to verify the contract against real adapters before SDK publication.
  Prototype verification uses the contract, loopback search, configured remote,
  SQLite indexer, and loadable-factory tests recorded below. The foundation gate
  is closed. Publishing the provider SDK still follows the release gates above.
- [x] **LIB-002 — Map the prototype operations and existing tests.** For each
  operation, list the named SDK entry points, existing native queries, host callers,
  wire commands, and response types. Identify the cutover order and the existing paths
  for operations outside the prototype. Capture baseline local, loopback, and UI
  results from the named tests in the acceptance section.

  | Cutover order | Named SDK entry point | Native execution, wire command and host caller | Result |
  | --- | --- | --- | --- |
  | 1. Search | `mc_library_open_track_search_async` | SQLite track reader. Remote sends `SearchTrackListQuery` in `send_raw_query`. The production server translates the request and calls the host's library_submit_operation_async callback with the borrowed library and waits on the socket thread. Structured `query_tracks` uses the same path. | Origin-bound `mc_track_list`. Raw replies contain ordered IDs, headers, durations and playlist entry IDs. |
  | 2. Track pages | `mc_library_query_tracks_async` | SQLite reader or `TrackProjectedPageQuery`, serialized as `TrackPageQuery`. The server decodes projected pages into typed requests. | `mc_track_page` with the requested fields and optional total |
  | 3. Projected metadata | `mc_track_list_read_async`, `mc_track_ref_read_async` | SQLite ID reads or remote `TrackMetadataBatchQuery`. Server browse and playback handlers project metadata from SDK track lists. | Origin-bound projected rows in `mc_track_page` |
  | 4. Category discovery | `mc_library_list_category_fields_async` | `AllCategoriesQuery` locally and by name on Remote. The server requests category fields through the borrowed library handle. | Borrowed array of category field names |
  | 4. Category browsing | `mc_library_filter_categories_by_name_async`, `mc_library_get_related_categories_async` | `CategoryListQuery` implements the native read. The server query-category handler selects the legacy `CategoryListQuery` or paged `CategoryPageQuery` wire name. | `mc_category_page` with entries, total and anchor position |
  | 4. Albums | `mc_library_list_albums_async` | Native and wire `AlbumListQuery`. The server submits typed album queries and encodes the existing response. | Borrowed album entries |
  | 5. Artwork | `mc_library_read_thumbnail_async` | Local artwork file or authenticated HTTP thumbnail endpoint. HTTP and MPRIS submit typed artwork reads, preserving the origin when available. | Callback-borrowed encoded bytes |

  The WebSocket server also submits typed requests for directory and category track lists,
  playlists and their mutations, sources, lyrics, play counts, and ratings.

  **Functional baseline.** Rebuilt detached commit `941281648` on Windows x64
  Release. `musikcore.abi.typed_track_queries`, `musikcore.abi.remote_query_transport`
  and `musikcube.ui.browse` passed both there and on the prototype.
  `musikcore.integration.api.backend_parity` failed on both trees at the same
  playback-restoration assertion (expected one start, queue index 1, position 12.5
  and wait mode). These runs establish behavior, not latency measurements.

Start with one end-to-end track search. Route the named SDK search through the common
submission path and the SQLite adapter, then use the same typed request through the
Remote adapter and production WebSocket server. Verify equivalent ordered results and
a legacy wire response before adding pages, category operations, and artwork. Keep the
first slice internal under LIB-001.

## 1. Typed request contract and host execution

- [x] **LIB-010 — Define the typed envelopes for the internal prototype.** Specify a stable operation tag and
  versioned C request and result payloads for search and list opening, page and
  metadata projection, category discovery and browsing, and thumbnail reads. Use the
  same category operation for genre, artist, and album. Specify filters, ordering,
  totals, positions and anchors where supported, and the current bounds on rows and
  byte lengths. Document ownership, size/version negotiation, unknown tags, and the
  permitted terminal statuses. Reuse existing C value types where their lifetimes and
  constraints fit. The plugin SDK declares the C layouts in
  [library-query.h](../../include/musikcore/plugin/library-operation.h).
  Requests borrow inputs through admission. Backends own result payloads and release
  them after the host callback returns, including rejected results. The host binds
  the result to its request's origin and generation.
  The public header test compiles the ABI in C11. Integration tests exercise query admission and borrowed result lifetimes through the loader.
- [x] **LIB-011 — Delegate query support to each instance.** The plugin receives the query and can return MC_ERROR_UNSUPPORTED. The host copies borrowed result data for delivery through the context dispatcher. The integration fixture exercises two instances of one factory with different supported sort orders.
- [x] **LIB-012 — Add one asynchronous submission path.** Route named SDK entry points
  such as `mc_library_open_track_search_async()` and
  `mc_library_read_thumbnail_async()` through common admission and execution with the
  typed host service. Both paths take an explicit library handle. Keep the named SDK
  calls responsible for their existing application validation and callback contracts.
  Capture the view, scope snapshot, and connection generation at admission. Copy or
  retain request inputs before returning. Reuse the context request registry and
  dispatcher for public completions. Give host-service consumers a completion path on
  their owning dispatcher or executor with explicit teardown rules. Existing
  synchronous plugin workers must be able to complete independently of application
  dispatch.
  The internal prototype routes named track search and thumbnail reads through
  `SubmitOperation()`. A synchronous host worker can run the same
  operation with `ExecuteLibraryOperation()`. SQLite reads run on the calling
  worker. Remote and plugin reads signal completion directly. The focused
  `typed_backend_search` integration
  test exercises both built-in backends while the application dispatcher is idle.
  The production WebSocket server now decodes legacy search and calls the
  hosted library's typed worker submission. The Windows Release `remote_audio`
  integration test authenticates to the staged server plugin, submits a fixed
  legacy search and checks all four reply fields. It also tests inherited empty
  source scope and structured track projection.
- [x] **LIB-013 — Make terminal delivery and cleanup explicit.** Specify ownership
  through reserve, submit, complete, cancel, disconnect, close, and shutdown. Let
  cancellation and completion select one terminal outcome. Rejected submissions have
  no callback. Accepted submissions get one terminal callback, including admission
  failures that occur after acceptance. Unregister pending backend work on
  cancellation where supported. Drop any later reply and release its payload. Stop
  admission, settle accepted work, quiesce instances, and drain delivery before
  unloading the provider. Reuse the existing exception barriers and lifetime rules.
  [Dispatch and request lifetime](../adr/0002-host-dispatch-and-request-lifetime.md) ·
  [Plugin unload lifetime](../adr/0007-c-provider-bootstrap-and-unload-lifetime.md)
  Built-in reads reuse the existing request registry for cancellation and terminal
  delivery. The result-contract and remote transport tests exercise those paths.
  On Windows x64 Release, `musikcore.integration.api.managed_remote` also covers
  local and HTTP thumbnail reads and cancellation of a pending HTTP response.
  The broader `backend_parity` run remains open at playback queue restoration.
  The configured-instance fixture exercises backend rejection after host admission,
  cancellation followed by a late successful reply, and shutdown with a held read.
  Each admitted request delivers once. The shutdown callback observes a quiesced
  instance while the module is still registered. This regression failed before
  the host drained provider requests and passed after the fix on Windows x64
  Release. Other native platforms are tracked under LIB-GATE-6.

## 2. Instance registry and built-in adapters

The managed context owns the configured-library registry. Its private API registers
configurations, enumerates them by stable ID, and opens, selects, or closes each
instance. Configuration lives for the context session. Closing a selected custom
library returns selection to Local. The existing Local and Remote defaults borrow
the engine services. Custom instances own their resources.

SQLite configuration takes a library directory and optional `enable_indexer`,
`scan_uris`, and `enabled_source_plugins`. Two live SQLite instances must use
different library directories. Remote configuration takes a host and its connection
settings. Two remote configurations may use the same host and display name.
The plugin SDK declares the experimental C factory and method tables in
[library-backend.h](../../include/musikcore/plugin/library.h). The SDK reports
`MC_LIBRARY_PROVIDER` when a backend plugin supplies the selected library.

- [x] **LIB-020 — Introduce factory-backed configured instances.** Reuse the plugin
  registry's typed capability registration for loadable factories and let built-in
  factories enter the same instance-opening path. Define the factory's create/open and
  destruction contract and the instance's submit, cancel, and quiesce
  hooks. Publish only fully opened instances and retain module ownership while their
  work is live. Give each configuration a stable ID, display name, factory identifier,
  and settings. Provide enumeration and selection by configured ID. Two views may
  share an open instance while capturing their own scopes. Separate configured
  identity and the lifetime of an open instance from its connection generation. A
  failed open releases that instance's resources and leaves other instances and the
  registry usable. Windows x64 Release passes
  `musikcore.integration.plugins.library_backend_instances` with a separately
  loaded C factory, overlapping track IDs, failed open, malformed results, held
  reads, and retained views across close and module shutdown.
  [Library views and execution](../adr/0012-library-view-and-query-execution.md)
- [x] **LIB-021 — Put SQLite behind the typed adapter.** Construct the existing
  executable queries with their existing bound SQL and local scheduling. Route managed
  and supported standalone reads through the adapter while preserving standalone
  reading without audio or indexing. Carry database, artwork, and indexing locations
  on the instance. Verify that opening a second SQLite library selects its own data
  and settings. [Local service](../../src/musikcore/library/LocalLibraryService.cpp) ·
  [Current managed submission](../../src/musikcore/api-impl/sdk/managed-query-submit.cpp)
- [x] **LIB-022 — Give SQLite instances independent indexing and source settings.**
  Open the optional indexer with the library's scan URIs and enabled-source settings.
  The SQLite indexer asks the existing registry for enabled
  `org.musikcube.indexer_source` factories and supplies their scan paths and
  source-scoped writers through the current contract. Preserve stable source IDs,
  checkpoints, rollback, and orphan-cleanup safeguards. Closing an instance stops its
  indexer and source workers. Read-only library access can use already indexed records
  without starting scanners. Provider discovery and indexer-source discovery stay
  separate, and this phase adds no shared source identifiers beyond the existing
  indexer contract. [Indexer source API](../../include/musikcore/plugin/indexer.h) ·
  [Source identity and checkpoints](../adr/0010-indexer-source-identity-and-checkpoints.md)
  Windows x64 Release passes `musikcore.integration.plugins.indexer_catalogs` for
  independent scan roots and source settings, duplicate-directory rejection,
  closing a library during another scan, pending SDK reads, and read-only reopen.
- [x] **LIB-023 — Put musikcube Remote behind the typed adapter.** Reuse explicit
  remote sessions and the current version negotiation, transport, limits, and
  decoding. Give each instance its own endpoint, authentication, state, capabilities,
  pending transport requests, and connection generation. Preserve default Local and
  Remote entry points as compatibility routes to their configured instances. Replace
  the `LibraryService::Type` branch for migrated submissions with dispatch by handle
  and capability. Existing callers of later operations keep their current paths.
  The private configured Remote factory owns one explicit session per open
  configuration. The managed Local and Remote selections also open their default
  configured views. Search dispatch follows the submit function retained by the
  view. Native Windows x64 Release passed the existing managed remote, query
  transport, and peer-version integration tests.
  [Remote service](../../src/musikcore/library/RemoteLibraryService.cpp) ·
  [Current managed services](../../src/musikcore/runtime/ContextManagedServices.cpp)
- [x] **LIB-024 — Enforce origin isolation through reconnect and close.** Bind handles
  and pending work to their captured origin and generation. Reconnecting an instance
  advances its generation while retaining its configured ID. Close settles only that
  instance's work. An old view may retain materialized results under current ownership
  rules. Further reads or actions that require its old session must fail. A different
  instance remains usable even when the same track ID, request ID on the wire, or
  display name appears in both.
  Native Windows x64 Release passed
  `musikcore.integration.api.configured_remote_instances`. Two password-checked
  loopback servers return overlapping track IDs and different album durations.
  The test holds searches on both during selection, reconnects Home, rejects a
  stale Home read, closes Home with work pending, and reopens its configured ID.
  Studio retains its results and source scope throughout.
  [Origin-bound results](../adr/0003-origin-bound-results-and-paged-metadata.md)

## 3. Protocol boundary cutover

- [x] **LIB-030 — Move migrated WebSocket translation into the server plugin.** Decode
  the existing commands, including the `raw_query_data` envelope and applicable
  structured browse requests, into typed requests. Use the library authorized for the
  connection and capture that connection's source scope. Submit through the typed host
  service, then serialize the typed result on the appropriate server executor. An
  application selection change must leave the hosted connection's library binding
  intact. Preserve query names, fields, pagination, authentication, and error
  responses. The server, MPRIS, and playback-remote fixtures now use borrowed library handles through
  `services->library_submit_operation_async()`. The old plugin library table has been removed.
  [Current server handler](../../src/plugins/server/WebSocketServerLibrary.cpp) ·
  [Typed submission contract](../../include/musikcore/plugin/library-operation.h)
- [ ] **LIB-031 — Preserve existing HTTP artwork and handle teardown.** For thumbnail
  reads, preserve the remote adapter's existing HTTP path and byte limit. Route the
  server's authenticated thumbnail handling through the typed artwork operation while
  retaining its URL and success/failure response. Tie server-side work to connection
  lifetime, release results if the connection is gone, and quiesce pending work when
  the plugin stops.
  HTTP and MPRIS now use typed artwork reads. Plugin shutdown settles owned reads
  before joining workers. Early cancellation on individual HTTP disconnects remains open.
  [SDK thumbnail path](../../src/musikcore/api-impl/sdk/library-thumbnail.cpp) ·
  [Server HTTP path](../../src/plugins/server/HttpServer.cpp)

## 4. Read-only provider and client selection

- [ ] **LIB-040 — Load a C fixture provider through real plugin discovery.** Return
  deterministic search, track page and metadata, category, and thumbnail results. Open
  the same factory with two configurations and use per-instance capabilities to omit
  at least one operation or option in the second instance. Use overlapping track IDs
  with different metadata, no source scans, and controllable completion and
  destruction hooks for tests. Verify that a partial factory-open failure cleans up
  and leaves its other instance usable.
- [ ] **LIB-041 — Select configured library instances in the TUI.** Enumerate
  instances on the SDK context, select them by identity, and rebind views and status
  to the new selection. Use capability descriptors to enable supported sorts,
  categories, and artwork and to hide or disable unsupported actions, including writes
  on the fixture. Keep pending completions tied to their original view and prevent
  them from updating the newly selected view. Preserve existing Local and Remote setup
  and playback behavior.
  [Current selection overlay](../../src/musikcube/app/overlay/SettingsOverlays.cpp) ·
  [Library switch test](../../tests/integration/app/library-switch.cpp)

## Open implementation questions

- [ ] **LIB-Q01 — Result shapes and versioning.** Decide which existing result handles
  the host can construct directly from versioned backend values. Specify how the
  server obtains IDs and projected fields from one origin without rebuilding a list
  through the application's selected library.
- [ ] **LIB-Q02 — Configuration and reopen semantics.** Locate the configured-instance
  records and map the existing Local and Remote defaults. Specify how the existing
  explicit remote session APIs coexist with configured IDs, what concurrent opens of
  the same SQLite database location do, and where per-library indexer settings live.
  Decide the persistence scope for the prototype without introducing provider auth or
  settings UX.
- [ ] **LIB-Q03 — Host completion and wire coverage.** Choose the server executor used
  for typed completions and document connection and module shutdown order. Identify
  which legacy query names and structured handlers must share the first cutover, and
  how to retain a compatibility fixture that cannot mask a protocol change by using
  the same new codec on both sides.

## Acceptance gates

Names marked **new** below are proposed CTest cases. Extend the named existing
regressions where they already cover the same boundary. Register new tests with their
`unit`, `integration`, or `ui` execution level and `contract` where they verify a
boundary. Use isolated roots, seeded libraries, staged fixture plugins, dynamic
loopback ports, and explicit test events for held replies and teardown ordering. Use
test-process deadlines to bound hangs. Production gates exercise the shared library
and actual plugin loader.
[CTest conventions](testing-design.md#build-system-integration) ·
[Test isolation](testing-design.md#test-isolation-and-hermeticity)

- [ ] **LIB-GATE-1 — SDK and host request contract.** Extend
  `musikcore.unit.plugins.contract_headers` and `musikcore.abi.dispatch`. Add
  `musikcore.integration.plugins.library_backend_contract` (**new**) for real
  discovery, C ABI length/version and tag validation, per-instance handling of unsupported queries,
  invalid result rejection and cleanup, input ownership,
  owner-thread completions, and one terminal delivery through cancel, late reply, and
  unload races. Verify unsupported queries reach the selected instance. Run
  `musikcore.abi.shared_c` and `musikcore.abi.exports` to cover existing entry points
  and any approved additions.
- [ ] **LIB-GATE-2 — Built-in parity and wire compatibility.** Extend
  `musikcore.integration.api.backend_parity`, `musikcore.abi.typed_track_queries`,
  and `musikcore.abi.remote_query_transport` for filtered/sorted search, category
  fields and anchors, selected-source projections, track-page totals and positions,
  missing records, and artwork bytes/errors. Add
  `musikcore.integration.plugins.library_backend_wire` (**new**) against the
  production server and a fixed legacy request/response fixture. Assert a WebSocket
  request reaches the typed host API with the authorized library and returns the
  existing wire payload. Check malformed or unauthorized requests, independent
  application selection changes, disconnected clients, and the HTTP thumbnail path.
  Exercise the new remote adapter against a legacy-compatible peer fixture as well.
- [ ] **LIB-GATE-3 — Concurrent instance and generation isolation.** Add
  `musikcore.integration.api.library_backend_instances` (**new**) beside
  `musikcore.abi.library_switch`, `musikcore.integration.api.managed_remote`, and
  `musikcore.integration.api.library_scope`. Open Home and Studio through the same
  factory against distinct authenticated loopback servers. Interleave gated pending
  requests with overlapping track IDs, distinct metadata, and different scopes. Switch
  selection while both have work pending and verify each completion retains its
  original library. Reject a Home track reference or origin-bound category handle
  submitted to Studio even when its numeric ID exists there. Reconnect Home and then
  close it with fresh work pending. Verify old Home handles and late replies are
  rejected where applicable, retained materialized results remain readable, and
  Studio's generation, requests, scopes, and handles are unaffected. Reopen Home by
  the same configured ID. Repeat the independent open/close and overlapping-ID checks
  with SQLite and the loaded fixture provider.
- [ ] **LIB-GATE-4 — SQLite indexing isolation.** Add
  `musikcore.integration.plugins.library_backend_indexer` (**new**) using the existing
  indexer fixture and run `musikcore.integration.runtime.indexer_provider_cancel`.
  Scan two libraries with different URIs and enabled-source settings. Verify writer
  scoping, per-library results, durable checkpoints, and unaffected work in the other
  library when one closes. Open a previously indexed library with indexing disabled
  and verify its saved records remain readable and its scanner never starts.
- [ ] **LIB-GATE-5 — Capability-driven client behavior.** Extend the app
  library-switch test and add `musikcube.ui.library_backend_selection` (**new**) using
  the existing TUI driver. Discover and switch between Local, Remote, and the two
  fixture instances, verify supported views and controls, and check that unsupported
  controls cannot submit work. Hold a result across selection to verify it cannot
  repaint the new view. Preserve the existing browse scenario.
- [ ] **LIB-GATE-6 — Record native evidence.** Use
  `node tests/scripts/run-tests.js --build-dir build/test --config Debug -- -R '<named CTest expression>'`
  for focused runs, and repeat in a native Release build. Run the production contract
  and integration gates on Linux, macOS, and Windows plus the UI gate on supported
  configurations of the chosen client. An ABI-only run cannot close production gates.
  Record platform, configuration, command, and results or an explicit
  maintainer-approved exception. Close each gate only within the verified scope.

## Later work

- [ ] Specify unknown-total or cursor-only page types and adapt clients that support
  them.
- [ ] Advertise provider support for playlist writes, ratings, and other library
  mutations so clients can discover capabilities before submitting.
- [ ] Design provider configuration, credentials and auth UX, and stable provider ID
  mapping for real accounts.
- [ ] Add external playback destinations and define identity and ordering for
  mixed-origin queues. Providers with playable bytes can use the existing stream
  factory contract.
- [ ] Package the SQLite and musikcube Remote adapters as loadable library plugins.
  For the local library plugin, link the bundled SQLite amalgamation and sqlean
  Unicode extension directly into the plugin. Move the SQLite connection wrappers,
  schema and indexer work, and local query execution behind that plugin.
  - Route standalone category reads through the local library plugin. The SDK
    currently opens `musik.db` directly in its standalone fallback.
  - Route playback queue save and restore through the local library plugin,
    preserving queue order and the saved position across restart.
  - Remove SQLite and sqlean from the production core target once all database
    callers use the plugin. Verify the installed local plugin, standalone reads,
    indexing, and playback queue restoration.
  [Standalone reads](../../src/musikcore/api-impl/sdk/library-categories.cpp)
  [Queue persistence](../../src/musikcore/audio/LocalPlaybackService.cpp)
  [Current linkage](../../src/musikcore/CMakeLists.txt)
