# ADR-0004. Runtime ownership and resource lifetimes

**Status** Accepted

**A context owns the services it starts and the requests submitted through
it. An independently opened library has its own lifetime.** Every operation
on a live engine service must identify the context that owns it.

For example, two tabs can show different views of the same database. Closing
one tab releases its handle. The other tab can keep searching, and requests
that were already accepted still get their callbacks.

## Who owns what?

| Resource | Owner |
| --- | --- |
| Configured services, including the default library writer | The engine context |
| Request IDs, cancellation and [callback delivery](0002-dispatch-cancellation-and-shutdown.md) | The context used to submit the request |
| Connections and worker for an independently opened writable database | The library service shared by writable views of that database |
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

## Why separate libraries from contexts?

A writer per context would tie each database to an event loop. One worker
for all libraries would let a slow read block every tab. Instead, one context
can serve many libraries, and several contexts can submit work to the same
library. Use separate contexts when a slow callback in one tab would delay
another tab's callbacks.

Handles, selections, results and accepted requests keep a library alive.
Shutting down a context stops its services. Old service handles cannot
restart them, and owned results keep their documented lifetimes.

See [service selection and local database access](../design/musikcore-c-abi-design.md#context-and-runtime-lifecycle).
