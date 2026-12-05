# Pluggable library backends

Status — proposal

[Low-level design and task list](musikcore-library-backends-lld.md)

Library operations submit typed requests to the backend associated with an explicit library handle. Local SQLite, a musikcube server connection, and a provider plugin can implement the same operations. The application SDK keeps named entry points such as `mc_library_open_track_search_async()`. Library plugins implement one asynchronous submission function and advertise the operations they support.

## Library views and backend selection

Today a library view owns its source scope and binds results to their origin. Query execution still chooses between a concrete SQLite reader and the managed local or remote services. On the wire, the client sends a named JSON query, and the server reconstructs an executable query through its registry. [Library view](../../src/musikcore/library/Library.h) · [Managed query routing](../../src/musikcore/api-impl/sdk/managed-query-submit.cpp) · [Query registry](../../src/musikcore/library/QueryRegistry.cpp)

Preserve the view and origin rules from ADR-0012. A view binds to one configured backend instance and captures its connection generation when applicable. A context enumerates available library instances and selects a view by identity. Several instances may use the same backend type. The view captures its source scope for each request, and results and track references retain their origin. Each instance decides which queries it supports during submission. [Library identity and query execution](../adr/0012-library-view-and-query-execution.md) · [Scope and query lifetime](../adr/0011-library-scope-query-lifetime.md)

### Backend factories and library instances

Every backend plugin registers a factory. The host can call it repeatedly with different configurations and keep the resulting instances open at the same time. A configured library has a stable identity, a display name, a factory identifier, and its settings. Opening a second view of the same configured library can reuse its open instance. Two configurations using the same factory remain independent library instances, even if their display names or endpoint URLs match.

For example, the musikcube remote factory can open **Home** and **Studio** in one context. Each instance owns its endpoint and authentication state, connection generation, and pending requests. Switching from Home to Studio keeps existing requests and results tied to their original library. Reconnecting Home advances only its connection generation. Closing Home settles its requests and releases its connection while Studio remains usable. The factory stays available for future opens.

The SQLite factory can likewise open two database paths, each with its own source configuration and optional indexer. A provider factory can open an instance for each configured account. A backend may reject a configuration it cannot open and report the reason. The host keeps other open instances available.

## Typed requests and execution

The common representation is a set of typed operations with defined inputs and results. Search specifies a filter and sort. Category browsing specifies a field, constraints, page, and optional anchor. Genre, artist, and album use the same category operation. These types describe library behavior independently of SQL, JSON, and any provider's API.

At the plugin boundary, each request carries a stable operation tag and a versioned C payload specific to that operation. A result carries the corresponding typed payload or a terminal status. A single submission function lets a plugin dispatch the operations it implements. Capabilities describe supported operations and relevant guarantees, including sort orders, category fields, and pagination. The host rejects unsupported requests before dispatch and validates returned values before exposing them to consumers. The existing named SDK entry points continue to validate application inputs and assemble requests.

| Backend | Execution |
| --- | --- |
| Local SQLite | Build the existing typed executable query and run it through the local reader or scheduler. The local backend owns SQL and transaction ordering. |
| Musikcube remote | Encode the typed request in the existing WebSocket protocol and decode the reply into the typed result. The connection adapter owns transport and wire compatibility. |
| Provider plugin | Translate supported operations to the provider's API and return typed results. The plugin owns authentication, connection state, and provider-specific request handling. |

## WebSocket translation

On the server, the WebSocket plugin decodes the incoming JSON into a typed request, selects the hosted library authorized for that connection, and submits through the host's typed library API. It converts the completion into the existing wire response. On the client, the remote adapter performs the reverse translation. Both sides preserve the current query names, request and response shapes, and error behavior for existing peers. [Server query handler](../../src/plugins/server/WebSocketServerLibrary.cpp) · [WebSocket client](../../src/musikcore/net/WebSocketClient.cpp)

```text
Application → named SDK function → typed request → selected backend

Remote backend → JSON request → WebSocket server plugin
                                     ↓ decode and authorize
                               host library submission
                                     ↓ typed request
                               hosted library backend
                                     ↓ typed result
Remote backend ← JSON response ← WebSocket server plugin
```

The WebSocket plugin receives a borrowed library handle in its bootstrap services. It submits through `services->library_submit_operation_async()`, which owns request admission and delivery. The server translates every supported raw library command before submitting it. Playback remotes receive the library handle as part of their bootstrap services. The server uses the library configured for that connection even if its host application switches its own selected library. [Typed submission contract](../../include/musikcore/plugin/library-operation.h)

## Identity, paging, and lifetime

- **Identity.** The host pairs a track or category identity with its library origin. A provider maps external identifiers to stable IDs for its library instance. Reconnection invalidates requests and handles that depend on the old connection generation. Materialized results remain readable under the existing ownership rules. [Origin-bound results](../adr/0003-origin-bound-results-and-paged-metadata.md)
- **Paging.** Backends that support today's desktop lists provide stable ordered results and the required totals and positions. Cursor-only or unknown-total results need a separate capability and result contract before a client can expose them in a compatible view. [Current projected page validation](../../src/musikcore/library/query/TrackProjectedPageQuery.cpp)
- **Requests.** The host copies or retains inputs before returning admission, owns request IDs and cancellation, and delivers one terminal completion for every accepted request on its dispatcher. Backend completions can race with cancellation or disconnect. The host settles delivery once and validates the origin before publishing results. Shutdown quiesces plugin work and drains callbacks before unload. [Dispatch and request lifetime](../adr/0002-host-dispatch-and-request-lifetime.md) · [Plugin lifetime](../adr/0007-c-provider-bootstrap-and-unload-lifetime.md)

## SQLite library plugin

Link SQLite and the bundled Unicode extension statically into the local library
plugin. The plugin owns the music database, including standalone reads, indexing,
and playback queue persistence. Core submits library operations for those paths
and drops its production SQLite dependency once they move. The musikcube Remote
plugin uses the remote protocol for library data.

## Source plugins and playback

The managed SQLite backend keeps its existing indexer. When indexing is enabled, the indexer creates enabled source plugins from the host registry and gives each source a writer scoped to its own identity. A source imports records using stable external IDs. Once stored, those records participate in SQLite search, categories, and local playlists like other tracks in that library. Opening an existing library for reads can still use its indexed records without starting scanners. [Local library setup](../../src/musikcore/library/LocalLibraryService.cpp) · [Source factory discovery](../../src/musikcore/library/Indexer.cpp) · [Indexer source identity](../adr/0010-indexer-source-identity-and-checkpoints.md)

A live provider library is a separate library backend with its own data and query capabilities. It may expose its own source groups if it supports source selection. Those groups belong to that library instance. The host keeps backend and indexer source registration separate, so a provider can offer a synced collection through the SQLite indexer, a live library, or both. The first backend plugin uses the existing host services and a read-only library, with source ingestion continuing through the indexer contract.

Library selection and playback destination are separate. If a provider supplies playable bytes, its track URI can resolve through a stream factory and the local engine. If playback belongs to the provider, an external destination adapter would forward controls and report provider state. Cross-library queues require their own identity and ordering contract. [Stream plugin API](../../include/musikcore/plugin/stream.h) · [Playback destination](../adr/0013-playback-destination.md)

## First delivery and acceptance

Prove search, track pages and metadata, categories, and artwork through SQLite, a musikcube remote connection, and a mock read-only plugin. Use the mock to verify library discovery and selection in one desktop client, including a library that supports only a subset of those operations. The existing clients can continue to use the same SDK library handles. Playlist writes, cursor paging, and provider playback can follow as separate capabilities.

Acceptance covers equivalent results for supported operations across the built-in backends, wire compatibility with existing peers, rejection of malformed or unsupported requests, and isolation of stale or foreign-origin handles. Exercise cancellation, disconnect, and plugin shutdown while requests are outstanding. Include an end-to-end WebSocket request that reaches the backend through the typed host API and returns the existing wire response.

Open two remote libraries from the same factory against separate authenticated loopback servers. Use overlapping track IDs and interleave requests across both instances. Switch the selected library with requests pending, then reconnect or close one instance. Verify that the other instance's requests, scope, and handles remain valid and that callbacks reach their originating library.
