# Finding your way around musikcore

The public contracts live in `include/musikcore/`. Inside `src/musikcore/`, `api-impl/sdk/` implements the application-facing handles, request completion, and callback registration. Its sibling `api-impl/plugin/` loads plugin modules and calls their registered capabilities. Library behavior lives in `library/`, playback behavior in `audio/`, and network transport in `net/`. The managed runtime owns the services and orders their startup and shutdown. [Runtime wiring](../src/musikcore/runtime/ContextManagedServices.cpp)

### Following a dispatch call

The context owns one dispatcher. Both the application’s `mc_context_post_sync()` and the plugin’s `post_sync` reach `Dispatcher::Call()`. A call on the owner runs immediately. From another thread, the caller sleeps until the owner has run the function and returned its result. An explicit async post always joins the queue for a later turn. Ordinary service calls make this decision internally. [C bindings](../src/musikcore/api-impl/sdk/dispatch.cpp) · [Plugin bindings](../src/musikcore/api-impl/plugin/PluginRuntime.cpp) · [Dispatcher](../src/musikcore/runtime/Dispatcher.cpp)

Database reads, library writes, and blocking network transfers can take longer than a UI turn. Their entry points submit a named operation and a completion. The worker does the operation, then wakes the context. The next host dispatch invokes the completion. A WebSocket operation already has a thread that receives its reply, so the socket finishes the request directly. [Library and socket requests](../src/musikcore/api-impl/sdk/managed-query-submit.cpp) · [Blocking network requests](../src/musikcore/api-impl/sdk/online.cpp)

### Reading a page from the local library

1. The application calls `mc_library_query_tracks_async()`. The SDK validates the query and captures the explicit or selected library view, requested fields and current filters. [SDK entry](../src/musikcore/api-impl/sdk/library.cpp) · [Track reads](../src/musikcore/api-impl/sdk/library-track-reads.cpp)
2. The library’s dispatcher runs the SQLite track reader. Views sharing a writer use the same dispatcher. Independent libraries can make progress concurrently. The async request owns the result until delivery. [Read submission](../src/musikcore/api-impl/sdk/async-library-read.h) · [Local read](../src/musikcore/api-impl/sdk/library-track-reads.cpp)
3. When the result is ready, the context signals the host. The host calls `mc_context_dispatch()` on its dispatcher thread, where the SDK settles the request and invokes its completion. [Dispatch implementation](../src/musikcore/api-impl/sdk/dispatch.cpp)

### Controlling playback on a remote server

1. The application calls `mc_playback_control()`, `mc_playback_seek()` or `mc_playback_set_volume()`. The dispatcher runs the control on its owner. The SDK validates the command and routes it to the service selected by `PlaybackDestination`. [Playback entry](../src/musikcore/api-impl/sdk/playback.cpp) · [Destination selection](../src/musikcore/audio/PlaybackDestination.cpp)
2. With a remote destination, `RemotePlaybackService::Control()` translates the command into a WebSocket request. Server state changes arrive separately. The destination posts those changes to the owner thread and checks that the same selection is still active before forwarding them. [Remote transport](../src/musikcore/net/RemotePlaybackService.cpp)
3. The SDK event code applies each listener's filter and checks its callback registration before delivery. The destination owns the decision about which server is current. The SDK owns the decision about which listener can receive the event. [Playback event delivery](../src/musikcore/api-impl/sdk/playback-events.cpp)

Standalone URI playback uses a separate SDK session. `mc_player_create()` gives it the context queue so decoder state changes wake the host, including hosts that only read snapshots. Registered callbacks receive the latest snapshot on dispatch. An internal `UriPlayer` constructed without a queue supports snapshot reads and returns `MC_ERROR_UNSUPPORTED` for callback registration. [URI session](../src/musikcore/api-impl/sdk/uri-player.cpp)

### Running an analyzer during an index scan

1. The host calls `mc_library_indexer_schedule()`. The runtime schedules the scan on the indexer. During analysis, its worker selects tracks, reads metadata, decodes audio, and checks for cancellation. [SDK entry](../src/musikcore/api-impl/sdk/indexer.cpp) · [Scan and commit policy](../src/musikcore/library/Indexer.cpp)
2. On that worker, the analyzer adapter owns the plugin instances and exposes the current audio buffer and pending metadata through call-scoped C views. The indexer finishes every analyzer that received a begin call, including after a failure. It saves the shared track edits only when decoding and all analyzers succeed and the scan is still active. [Analyzer adapter](../src/musikcore/api-impl/plugin/Analyzer.cpp) · [Plugin contract](../include/musikcore/plugin/analyzer.h)
3. The runtime subscribes to indexer progress and completion. It publishes those events to the context for delivery on the host dispatcher thread. [Runtime subscriptions](../src/musikcore/runtime/ContextManagedServices.cpp) · [Indexer events](../src/musikcore/api-impl/sdk/indexer.cpp)
