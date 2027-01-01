# ADR-0004. Runtime ownership and resource lifetimes

**Status** Accepted

**A context owns its local library writers, optional indexers and requests.**
Pass the opening context when using a local view or its results.

For example, two tabs can show different views of the same database. Closing
one tab releases its handle. The other tab can keep searching, and requests
that were already accepted still get their callbacks.

## Who owns what?

| Resource | Owner |
| --- | --- |
| Configured services, including the default library writer | The engine context |
| Request IDs, cancellation and [callback delivery](0002-dispatch-cancellation-and-shutdown.md) | The context used to submit the request |
| Database connection, query worker and optional indexer | One writer per file in the opening context |
| [Source filters](0009-library-scope-query-lifetime.md) | The library view |
| [Ordered IDs and original library](0003-origin-bound-results-and-paged-metadata.md) | The search result |
| Loaded [plugin modules](0006-c-provider-bootstrap-and-unload-lifetime.md) | The engine's plugin session |
| [Playback workers](0007-playback-threading-model.md) | The playback session that started them |
| [Standalone player and media handles](0005-media-services-and-resource-ownership.md) | The app that created them |

## Why require the engine context?

A process can run one configured engine alongside multiple contexts that
only handle requests. Inferring the engine from process state once let a
search context change the equalizer while only the engine context received
the update.

Pass the owner to live plugin, equalizer, output and visualizer operations.
A handle that already identifies its owner is enough. Playback plugins get
specific controls so they need no access to unrelated application services.
Saved preferences, settings stores and logging configuration remain shared
across the process.

The app chooses services at startup. The context adds prerequisites and
manages startup and shutdown order. Changing the set requires a new context.
This avoids asking each app to undo a partially completed service change.

## Why share a writer within one context?

A scanner uses providers belonging to the engine. Sharing a writable view
between contexts left no single owner responsible for stopping those providers
after the last scan. Requiring a separate engine per library would duplicate
playback and plugin state. Each database now has its own worker and shares the
opening context’s callback dispatcher. This keeps a slow database query from
blocking queries on another database. A slow host callback can still delay
other callbacks.

Closing a tab releases the view. Its writer stays open until context shutdown,
so closing the last tab cannot stop a worker from its own completion callback.
The cost is that each opened writer keeps its resources and file reservation
until shutdown. Another context can inspect that file through its own read-only
view. Owned results keep their documented lifetimes.

See [service selection and local database access](../design/musikcore-c-abi-design.md#context-and-runtime-lifecycle).
