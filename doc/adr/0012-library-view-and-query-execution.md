# ADR-0012 — Separate library identity from query execution

Status: accepted

## Context

Playlist moves exposed a maintenance problem. Adding one query required a virtual
method on the consumer library, a default implementation for standalone libraries,
and a method on a templated adapter. The native local and remote backends already
owned the queues and connections that executed the query.

## Decision

An opaque `mc_library` retains a concrete `Library`. A view identifies the
library and owns its source selection. Results retain their originating view.
A remote view follows its database across reconnects. Each submission captures
one connection as described in [ADR-0019](0019-remote-library-reconnection.md).

The native view and scope state live under `library/`. The C handles, scope
notifications, and request completion adapters live under `api-impl/sdk/`. Host-side
plugin services live under `api-impl/plugin/` and can use the same native view.

Each library operation constructs its typed query and converts the result.
Managed submission queues it locally or sends it on the captured remote
connection. Standalone libraries execute their supported reads against SQLite.
For example, all three paths use the same category paging query and conversion.

Application and plugin boundaries share filter validation and native search
construction. Their admission and completion rules remain separate; synchronous
plugin-worker calls do not wait on public asynchronous request dispatch.
Single-track playback reads, batch reads, and SDK projections use the same native
projected metadata reader and owned-page adoption, preserving the existing remote
wire operations. Playback pins its current/recent/prepared metadata independently
of the evictable display cache.

## Consequences

Adding a playlist operation requires its typed query and consumer entry point.
The view and native backend interfaces stay independent of the playlist API.
Standalone access still works without initializing the audio engine or indexer.
The isolated ABI test runtime supplies stubs for managed operations. Production
integration tests exercise the actual implementations, including unsupported
writes through standalone handles.
