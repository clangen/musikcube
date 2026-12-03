# SDK, plugin, library, and playback implementation audit

Working review, 2026-12-02. The findings below track candidate changes. They are not accepted architectural decisions. The review followed representative production paths across the public headers, host implementations, engine services, and in-tree consumers. It also consulted the [SDK removal design](musikcore-sdk-removal-design.md). Evidence about the code supports conclusions about duplicated responsibility. It does not establish how contributors coordinated.

## Where the layers earn their keep

| Path traced | Responsibility at each crossing | Finding |
| --- | --- | --- |
| ALSA output registration and creation | The plugin's C++ adapter builds a static C vtable. The host validates a foreign table during registration. The registry locates it within a loaded session. The audio output owner prepares, stops, and destroys the device. | These are different jobs. The same factory family is nevertheless selected and looked up more often than necessary. |
| Server search and category requests | The server interprets wire options. The host admits a named query. The library decodes and runs it. A plugin track list carries IDs and their library of origin. | Category option validation now lives in the library. Some typed operations also overlap the named-query route. |
| Playback remote command | A worker submits a command. The host admits it to a bounded queue. The owner thread executes it through playback and delivers a terminal callback. The selected backend implements the transport action. | Thread handoff and routing are necessary. Command validity is independently decided twice, with different answers. |
| Local playback event delivered through a selectable destination | The engine emits a change. The destination forwards it while local playback is selected. The handle delivers to its current subscriber. | Selection and subscription have distinct lifetimes. There is also a second queued notification on the local path, worth measuring before changing delivery. |

## Cross-layer findings

### 1. Let the library own decoding and validation of named queries

The plugin service delegates named query decoding to the library registry. The registry parses each wire request once, reads its name, and passes the whole JSON object by const reference to the selected decoder. AllCategoriesQuery serializes empty options as an object. Its decoder also accepts null from older peers. CategoryListQuery constructs the same category query as a local caller and checks the wire output type against the derived value. Album, category-track, and category-list queries validate and decode their regular and extended predicates together. Track-sort and selection validation run in shared wire decoders. Metadata mode and track-page limits are checked by their owning queries. [Plugin entry](../../src/musikcore/api-impl/plugin/PluginLibraryService.cpp) · [Registry](../../src/musikcore/library/QueryRegistry.cpp) · [Category decoder](../../src/musikcore/library/query/CategoryListQuery.cpp)

- [x] Consolidate category field classification, page validation, and predicate decoding before scheduling.
- [x] Exercise mismatched output type at the decoder and plugin entry, successful category queries, and the Android-style request. The decoder regression accepted the mismatched type on the original implementation. [Category wire tests](../../tests/integration/transport/remote-categories.cpp) · [Plugin service tests](../../tests/integration/transport/remote-query-transport.cpp)

**Production route inventory**

| Plugin operation | In-tree server behavior |
| --- | --- |
| search_tracks | Track browsing and play-by-search use named search with connection scope. The typed local call takes text, category selections, order, limit, and offset. It also accepts an optional per-request source scope. The transport fixture exercises it directly. |
| tracks_by_category, tracks_by_categories | The server uses named category-track queries with scope, or a named playlist query for explicit playlist membership. |
| list_categories, list_filtered_categories, list_albums | Browsing uses named category or album queries with scope. |
| list_category_fields, tracks_by_external_ids, tracks_by_ids | These have production callers. The server uses the last operation to rebuild a track-list handle from ordered IDs returned by named queries. |

The server records scope per connection and forwards it into browse queries. Application library search separately captures scope from its library handle. The nine typed search, category, album, and ID lookup operations now accept an optional scope immediately after the host context. Browse queries apply the supplied source selection. Explicit identity resolution, saved playlist membership, and category field enumeration preserve their existing meanings. The existing server routes still use their previous named or unrestricted operations. Rebuild plugins using these changed experimental callback signatures together with the host. The server tests exercise simultaneous scoped and unscoped connections, a paged playlist, and a count-only search with a range that would otherwise exclude rows. [Server routing](../../src/plugins/server/WebSocketServerLibrary.cpp) · [Server entry](../../src/plugins/server/WebSocketServer.cpp) · [Application search](../../src/musikcore/api-impl/sdk/library-track-reads.cpp) · [Runtime scenarios](../../tests/integration/musikcore/managed-runtime.cpp)

### 2. Give playback command validity one implementation

- [x] The direct C entry and plugin remote now share `mc_playback::ValidateCommand()`. The plugin rejects invalid requests before accepting callback ownership. The direct entry still reports unsupported commands separately from invalid values. Queue admission and playback thread checks stay with their respective owners.
- [x] Closed the gap in the unreleased command enum. Pause moved from 17 to 16 and resume from 18 to 17. Rebuild numeric clients together with the SDK because an old pause request would now resume playback. The .NET binding mirrors both values. Android sends command names over WebSocket, and Rust uses the SDK constants. [Command values](../../include/musikcore/playback.h) · [Plugin admission](../../src/musikcore/api-impl/plugin/PluginPlaybackRemotes.cpp) · [Playback validation](../../src/musikcore/api-impl/sdk/playback.cpp)

### 3. Remove repeated plugin lookup work while preserving family-specific cleanup

The media host now skips disabled entries and looks up four factory types per enabled plugin. Each lookup obtains the capability table and host from the same registry scan. This reduces registry lock acquisitions during media-host construction from eight per entry to four per enabled entry and zero per disabled entry. Startup time was not benchmarked. [Media host construction](../../src/musikcore/api-impl/plugin/PluginMediaService.cpp) · [Factory constructor](../../src/musikcore/api-impl/plugin/PluginRegistry.h) · [Lookup implementations](../../src/musikcore/api-impl/plugin/PluginRegistry.cpp) · [Service forwarding](../../src/musikcore/api-impl/plugin/PluginRuntime.cpp)

- [x] Resolve the table and host under one registry lock. The lifecycle test checks that an unsupported capability retains its loaded plugin's host and an unknown ID returns neither table nor host.
- [x] Preserve family-specific cleanup. An output factory may return a partial instance on failure and the host must stop it before destruction. A decoder factory must leave the slot empty on failure. A generic factory cleanup policy would obscure that ownership distinction. The header-only C++ adapter generates a table inside a particular plugin binary, while host validation also has to handle independently built C plugins. [Output contract](../../include/musikcore/plugin/output.h) · [Output owner](../../src/musikcore/audio/Output.cpp) · [Decoder contract](../../include/musikcore/plugin/decoder.h) · [ALSA registration](../../src/plugins/alsaout/alsaout_plugin.cpp)

### 4. Characterize two more expensive-looking paths before removing layers

- [x] **Local track reads.** The local implementation of `EnqueueAndWait(..., kWaitIndefinite)` acquires the service mutex, checks for closure, and calls `RunQuery()` inline. The service worker pops queued work under that mutex and releases it before execution. A track read therefore has no FIFO guarantee relative to previously submitted writes. In the indexed fixture, a gate held the worker while a rating change from 0 to 5 waited behind it. A subsequent `ReadPageNow()` returned 0 before release and 5 after the write finished. Code that needs the new value must wait for successful write completion. [Local execution and shutdown](../../src/musikcore/library/LocalLibraryService.cpp) · [Track read command](../../src/musikcore/api-impl/sdk/library-track-reads.cpp)

  A temporary probe alternated three routes for the same single-track rating projection, 100 samples each, on a warm indexed fixture on macOS. Times include the synchronous call and result check. The service-connection prototype used the same typed SQL without cancellation. These measurements describe an uncontended small read.

  | Route | Median | 95th percentile |
  | --- | ---: | ---: |
  | Current command and dedicated reader | 27.8 µs | 50.9 µs |
  | Dedicated reader called directly | 25.9 µs | 43.0 µs |
  | Command using the service connection | 29.8 µs | 61.5 µs |

  The dedicated reader opens read-only with a private 256 KiB cache and serializes each operation on its connection. A temporary SQLite probe flipped the cancellation flag during a running recursive statement, observed `SQLITE_INTERRUPT`, and successfully ran the next statement. Cancellation installs connection-wide progress and busy handlers and clears both on scope exit. Using that guard on the shared service connection would displace its ten-second busy timeout and expose concurrent service work to the read's handlers. [Reader](../../src/musikcore/library/query/SqliteTrackReader.cpp) · [Cancellation](../../src/musikcore/db/ScopedQueryCancellation.h) · [Service connection setup](../../src/musikcore/db/Connection.cpp)

  Keep the dedicated reader. The remaining consolidation candidate is the command wrapper. Today its service lock rejects reads after closure, keeps close from passing an admitted read, and serializes reads against other inline service calls. Before removing it, establish the intended behavior for a retained library during shutdown and overlap with synchronous writes. The timing probe did not exercise those races.

- [x] **Playback event forwarding.** Keep deferred listener delivery. A temporary probe in the production playback integration fixture counted posts targeting the engine and destination dispatchers. It used one listener filtered to volume and state, with the two queues dispatched separately on the owner thread to control the interval between forwarding and delivery. The managed runtime normally supplies the same queue to both. [Runtime wiring](../../src/musikcore/runtime/ContextManagedServices.cpp) · [Destination selection](../../src/musikcore/api-impl/sdk/playback-destination.cpp) · [Event delivery](../../src/musikcore/api-impl/sdk/playback-events.cpp)

  | Scenario | Observed queue posts and listener calls |
  | --- | --- |
  | Publish volume, state, volume before dispatch | One engine post and one destination post. The listener received volume then state, once each. |
  | Repeat the burst and replace the callback after forwarding | One post on each queue. Neither registration received the old burst. Inline delivery would already have called the old registration twice. |
  | Forward volume, then select remote before listener delivery | The listener received volume then state after selection. The pending volume and selection refresh shared a delivery. In this run the engine received one post and the destination received three, including remote transport work. Connection activity can vary that count. |

  Immediate forwarding would change which callback runs and when it can observe a destination switch. The probe measured posts and delivery order only. It did not measure wall-clock latency.


## Findings within individual layers

| Candidate | Change and verification |
| --- | --- |
| Context shutdown allocation failure | Fixed. With a pending external read, failing the hook-vector allocation returned an internal error and left retry and destroy returning busy. Shutdown now reserves storage before claiming dispatch under the same lock. The regression verifies retry invokes cancellation and completion once, ignores a late success, and permits destruction. [Context implementation](../../src/musikcore/api-impl/sdk/context.cpp) · [Allocation regression](../../tests/integration/api/context-allocation.cpp) |
| Playback remote command drain | Implemented. After admission closes, the owner detaches pending commands under one lock and delivers cancellations outside it in FIFO order. Normal delivery and cancellation use the same completion selection. The manager still stops all remotes and cancels all commands before joining workers. [Remote implementation](../../src/musikcore/api-impl/plugin/PluginPlaybackRemotes.cpp) |
| Mandatory plugin callbacks | Implemented. Seven mandatory callback sites use the registry factory’s guarded void invocation. Missing factories and throwing callbacks terminate with diagnostics. Creation and join keep their own result handling. [Registry invocation](../../src/musikcore/api-impl/plugin/PluginRegistry.h) · [Page completion](../../src/musikcore/api-impl/plugin/PluginLibraryService.cpp) |
| Context event delivery | Implemented. `captureCallback()` snapshots each registration under the context mutex and rechecks its generation before each invocation. Library and equalizer still coalesce notifications. Indexer and playlist retain per-event checks. The ABI dispatch test replaces a playlist callback during delivery, verifies the second queued event is discarded, and delivers a fresh event to the replacement. [Context dispatcher](../../src/musikcore/api-impl/sdk/context.cpp) · [Dispatch tests](../../tests/integration/api/dispatch.cpp) |
| Scoped library reads | Implemented. Local reads and managed queries use the existing scope request to check the captured scope before local work and to admit the completion on delivery. The completion owns the request through dispatch. Remote submission still checks cancellation after transport admission and discards a newly accepted query when cancellation won the race. [Scope request](../../src/musikcore/api-impl/sdk/scoped-library-request.h) · [Async reads](../../src/musikcore/api-impl/sdk/async-library-read.h) · [Managed queries](../../src/musikcore/api-impl/sdk/managed-query-submit.cpp) · [Scope tests](../../tests/integration/api/library-scope.cpp) |
| Borrowed category strings | Implemented. All three synchronous plugin paths build C views in one pass over retained query rows. Filtered and unfiltered category lists share delivery. The result owns the strings until the callback returns. [Plugin service](../../src/musikcore/api-impl/plugin/PluginLibraryService.cpp) · [SDK category results](../../src/musikcore/api-impl/sdk/library-categories.cpp) |
| C++ list completion | Fixed. Both wrappers previously lost the completion when allocation failed during result conversion. `ListCategoryFields()` and `ListPlaylists()` now use `completeEntryList()`, which delivers one internal-error completion with an empty list and a diagnostic. The C++17 regression injects the failure after admission through each public wrapper. [List wrappers](../../include/musikcore/library.hpp) · [Regression test](../../tests/unit/musikcore/api-impl/sdk/list-completion.cpp) |
| C++ plugin registration | Implemented. Decoder, DSP, output, indexer source, and subtrack stream pass their static factory tables to the existing named overloads. The shared helper supplies the capability ID and table size and returns the host's registration result. This removed 20 net lines across five SDK headers. [Typed registration](../../include/musikcore/plugin/registration.hpp) · [Visualizer precedent](../../include/musikcore/plugin/visualizer.hpp) |

The registry's owner-thread reentry check, subscription disconnect's cross-callback wait rule, and media shutdown's active-operation count answer three different lifetime questions. In particular, media shutdown must interrupt blocked operations, wait for admitted calls, then close the retained roots. Preserve these distinctions in any shared implementation. [Plugin call state](../../src/musikcore/api-impl/plugin/PluginCallState.h) · [Subscription disconnect](../../include/musikcore/subscriptions.hpp) · [Media shutdown](../../src/musikcore/api-impl/sdk/media.cpp)

## Plugin loader, registry, and process services

The [plugin host simplification proposal](plugin-host-simplification.md) develops this finding into naming, ownership, and implementation recommendations.

The original three pairs contained 1,954 physical lines. The refactor gives one opened binary the name `PluginModule`, keeps session discovery in `PluginRegistry`, and puts process binding in `PluginRuntime`. Settings now resolve a single plugin name and configuration. Outputs and visualizers enumerate matching capabilities directly. See the linked design for baseline measurements and the UTF-8 cost tradeoff.

## Original suggested order and verification status

1. Reproduce the shutdown allocation failure and the reserved playback command through their real entry points. Agree on the latter's callback contract before changing admission.
2. Use category query decoding as the first cross-layer refactor. It has an identifiable semantic owner, two visible parsings of the same input, and a production caller. Removing the intermediate category string vectors and duplicate registry scans are smaller independent changes.
3. Establish scope and wire parity before consolidating server query routes. Measure the local read and event paths before changing their scheduling.

The initial audit used source traces and a wrapper probe. The completed items above record subsequent implementation and targeted verification. The findings establish specific places to remove work without estimating savings across unreviewed plugin families or platforms.
