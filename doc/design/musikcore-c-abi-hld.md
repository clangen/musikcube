# musikcore C ABI modernization: high-level design

Status: active migration; foundation stabilization in progress

## Current delivery goal

Finish the core application C API and integrate musikcube through its strictly
header-only C++ wrapper. The [foundation gate](musikcore-c-abi-lld.md#core-c-api-foundation-gate)
comes first. Then close the application API gaps, migrate the remaining
consumers, and reach core release-candidate quality before beginning
plugin/provider API work.

This document owns architecture and sequencing, and links the decision records
in `doc/adr/`.
The [LLD](musikcore-c-abi-lld.md) owns the implemented contract, acceptance
criteria, task status, and validation commands. Public headers define individual
parameters and lifetimes; tests verify their behavior. The detailed API/SDK
design describes the target, including deferred surfaces.

## Purpose

This document defines the high-level architecture and migration sequence for
making musikcore:

- Consumable as a stable native shared library from multiple languages and
  runtimes.
- Extensible through a C plugin SDK so decoders, encoders, streams, outputs,
  DSPs, tag readers, and other providers do not depend on a C++ ABI.
- Testable first at the public API and plugin SDK boundary, then inward at the
  component level and outward through applications and release packages.

Detailed interface proposals are in
[musikcore-c-abi-design.md](musikcore-c-abi-design.md). The executable testing
strategy is in [testing-design.md](testing-design.md). Concrete implementation
tasks and acceptance gates are in
[musikcore-c-abi-lld.md](musikcore-c-abi-lld.md).

## Context

At the start of this refactor, musikcore had two boundary mechanisms:

- A C API that forwards through opaque values into C++ interfaces.
- Plugin entry points with C linkage that return C++ interface pointers.

Those boundaries motivated the replacement described in
[ADR-0001](../adr/0001-c-abi-and-core-first-refactor.md). The previous C API
had ambiguous ownership, inconsistent errors, incomplete async behavior, and
callback/threading hazards. Its declarations are now retired. Existing plugin
entry points still expose C++ vtables and compiler ABI despite their C linkage.

Unix-like and Windows builds use a shared musikcore library for the
application. On Windows the GUI and console frontends import the same
`musikcore.dll`. The application C ABI remains experimental until freeze.

Forcing the current implementation into a Windows DLL before the C ABI is
defined would introduce avoidable risk:

- Private C++ symbols and vtables would cross the DLL boundary.
- CRT and allocator differences could corrupt cross-module objects.
- Debug and Release configurations could expose incompatible layouts.
- Existing C++ plugin interfaces would remain compiler-dependent.
- The process could accidentally contain duplicate musikcore global state if
  static and shared variants were loaded together.

The new shared-library artifact must therefore follow the minimal C ABI, not
precede it.

## Goals

- Establish a stable, versioned C ABI as musikcore's only promised binary ABI.
- Separate application-facing operations from plugin-provider interfaces.
- Keep memory allocation and destruction within the originating module.
- Support deterministic async operations and event delivery across runtimes.
- Preserve zero-copy PCM paths.
- Make metadata queries efficient through immutable, page-owned snapshots.
- Exercise every public contract through separately compiled C consumers and
  C plugins.
- Migrate musikcube through an idiomatic C++ wrapper over the public ABI.
- Preserve a working application throughout the migration.
- Freeze ABI major version 1 only after application and plugin dogfooding on
  Windows, macOS, and Linux.

## Non-goals

- Maintaining compatibility with the existing `mcsdk_*` API.
- Maintaining the current C++ plugin ABI after in-tree migrations finish.
- Exposing the internal C++ object graph as a public object model.
- Shipping the experimental shared façade before it has a usable supported
  surface.
- Supporting untrusted in-process plugins.
- Rewriting the musikcore implementation in C.
- Defining an out-of-process RPC protocol in this project phase.

## Current experimental scope

The installed names are `mc_*`, `include/musikcore`, and `musikcore-abi0`.
ABI0 is experimental; callers and the library must be rebuilt together after
interface changes. Successful context or identity creation does not imply a
running library connection, plugin loader, or audio session.

| Surface | Standalone ABI0 | Production-bound core |
| --- | --- | --- |
| Context, dispatch, cancellation, shutdown, errors | Supported | Supported |
| Local queries, search, result/range reads | Supported against `musik.db` | Selected typed backend |
| Remote queries and projected reads | Identity only; no public connection factory | Live connection-generation adapter; projection limits in `library.h` |
| Category/directory selection and playlists | Unsupported without adapter | Typed local/remote queries |
| Playback and queues | No public session factory | Handle bound to the application's session |
| Plugin loading, notifications, settings, indexing | No public surface yet | Private implementation services |

Existing bound operations are migration steps, not a finished embedding API.
Public runtime/session ownership and the remaining application consumers must
be addressed before the app can stop depending on private core services.

## Architectural principles

### The C ABI is the contract

Only C declarations, opaque handles, fixed-layout value structures, and C
function tables cross module boundaries. C++ exceptions, classes, references,
STL objects, RTTI, and compiler-defined layouts remain private.

[ADR-0011](../adr/0011-abi-layout-and-event-payloads.md) defines which records
carry a byte count and how listeners interpret tagged payloads.

Language-specific APIs are wrappers over the C ABI. The initial official
wrapper is C++ and is used by musikcube. Other bindings can be generated or
implemented once the ABI has been validated.

### Consumer and provider surfaces are separate

The public C API and C SDK share primitive definitions but serve opposite call
directions:

- The public API lets applications call musikcore.
- The C SDK lets musikcore call plugin-provided implementations.

The public API favors commands, immutable snapshots, async requests with per-request callbacks,
and a queue for unsolicited notifications. The SDK favors explicitly versioned function tables because the
host must invoke providers directly, including in audio paths.

The public headers live under `include/musikcore/`. The implementation of the
application SDK lives in `src/musikcore/api-impl/sdk/`. The host loads plugins and
implements their services in `src/musikcore/api-impl/plugin/`. Both call the native
subsystems for library, playback, and indexing behavior.

### Ownership never depends on a shared allocator

The module that creates an allocation or object destroys it:

- Applications destroy core handles through public API functions.
- Plugins destroy provider instances through their own function tables.
- Host audio buffers are created, mapped, unmapped, and recycled through host
  services.
- Strings cross as views, caller buffers, or storage owned by an explicit
  parent object.

This permits different CRT selections on Windows and different language
runtimes without requiring a common heap.

### Async behavior is part of the contract

Database queries, metadata loading, indexing, and other potentially blocking
work do not become synchronous merely because they cross a C API.

The host chooses the dispatcher thread that delivers request completions.
[ADR-0002](../adr/0002-dispatch-cancellation-and-shutdown.md) explains how
dispatch, cancellation and shutdown work together. Other callbacks, including
wakeup hooks and source filter notifications, have their own threading rules.

### Tests define observable behavior

API and SDK behavior is written as a black-box contract test before or with the
implementation. Tests compile separately against public headers and cross the
actual shared-library or dynamic-plugin boundary.

Unit tests fan inward where a state machine or algorithm needs more precise
coverage. Integration and packaging tests fan outward once the boundary works
in isolation.

### The ABI remains experimental during migration

The new surface uses an ABI version 0 or an explicitly experimental library
name until both of these are true:

- musikcube exercises the public API through its C++ wrapper.
- At least one production plugin exercises the provider SDK.

This prevents premature compatibility commitments while real consumers expose
missing operations or awkward ownership.

## Target architecture

```text
                         musikcore C++ implementation
                                    |
                         private adapter layer
                                    |
                 +------------------+------------------+
                 |                                     |
          public C API                            C plugin host
                 |                                     |
       +---------+---------+                   C SDK function tables
       |                   |                             |
 C++ wrapper         other bindings              provider plugins
       |
   musikcube
```

The final release topology is:

```text
musikcube ──> C++ wrapper ──> libmusikcore C ABI ──> private C++ core

plugin DLL/.so/.dylib ──> C SDK tables <───────────┘
```

Applications do not link private implementation libraries. Plugins do not link
or return private C++ interfaces.

## Transition architecture

The transition deliberately separates the production application from the
experimental ABI.

### Stage A: initial production topology

```text
Windows musikcube ──> static musikcore
Unix musikcube    ──> current internal shared musikcore
existing plugins  ──> current C++ SDK interfaces
```

Testing infrastructure and ABI header design begin without changing this
topology.

### Stage B: experimental façade

After the minimal ABI foundation exists:

```text
contract C consumer ──> experimental musikcore ABI shared library
                                  |
                            private core code
                                  |
pure-C fixture plugin ──> experimental C SDK host

production musikcube ──> production musikcore (legacy core and consumer C API)
```

The experimental library has a distinct logical and output name, such as
`musikcore-abi0`, so it cannot accidentally replace the current production
target. It is initially a development and test artifact.

No process may link the private implementation statically and also load the
experimental shared façade. Doing so would duplicate singletons, message
queues, plugin registries, database state, and audio globals.

### Stage C: application migration

Individual musikcube features move through the C++ wrapper to the consumer
C API compiled into production musikcore. The production build shares its
SQLite implementation and extensions with the new API. The separate ABI0
shared target remains available for contract tests and the pilot. Temporary
internal adapters preserve existing behavior behind the façade.

That application migration preserved its working path until the public surface
covered the required behavior. The provider replacement uses its own branch and
cuts over one family at a time. Migrated families use only the C contract;
other families keep their existing implementations until their cutover. This
keeps the app usable without compatibility exports or C-to-old-SDK adapters.

#### Library routing and identity

The current app owns one context for request dispatch, cancellation, and
shutdown. An explicit library handle selects the local or remote backend.
Consumer operations pass typed queries through that handle and return the
same owned results for either backend. Discovery, connection settings, and
library selection expose the backend distinction.

The header-only C++ `api::Library` owns an opaque C `mc_library` handle.
The handle retains its library origin and source selection. Remote views
follow the same authenticated database across reconnects. Retained results,
track references and the local play queue remain usable.

C entry points validate inputs. Each operation constructs its typed query and
converts its result in one place. Managed operations submit to the existing
`LocalLibraryService` or `RemoteLibraryService`. The local backend orders reads
with writes. Remote requests use the captured connection generation.
Standalone library reads run against SQLite without starting an engine.
Plugin services keep their own ABI and can use the captured view to validate
the origin of a result.

[ADR-0003](../adr/0003-origin-bound-results-and-paged-metadata.md) explains
why typed queries belong to operations and results retain their view.

[ADR-0004](../adr/0004-runtime-ownership-and-resource-lifetimes.md) explains how
one context owns multiple local libraries and which operations require
the engine context.
[ADR-0012](../adr/0012-library-status-and-observers.md) defines view identity,
capabilities and the choice of which library to observe.
[ADR-0013](../adr/0013-playback-session-identity.md) describes how a queue
retains its source across browsing changes and matches it after restart.
[ADR-0014](../adr/0014-remote-library-reconnection.md) defines when a remote
view resumes and why interrupted requests are never replayed.
The [multi-library handoff](multi-library-handoff.md) records the agreed phases.
The engine starts on the default local library. Clients connect remote sessions explicitly.
The [release checklist](musikcore-c-abi-lld-release.md#isolated-readwrite-contexts)
tracks verification before 1.0.

Search results and track identities stay bound to their originating library.
The result retains a stable order for page reads. A deleted track keeps
its position. The client retains remote result IDs and uses the existing
typed batch query for metadata. A disconnect leaves materialized pages
readable and ends reads tied to the old connection. Every accepted request settles
once on the dispatcher, including when a reply races with cancellation or
disconnect. Queries target the library handle, and playback
uses the originating library to resolve media for the client.

Local and remote Track Search use the same public wrapper. See the
[parity checks](musikcore-c-abi-lld-core.md#phase-5-gate) for the coverage
and remaining platform checks. [Advanced search and smart playlists](musikcore-track-predicates-and-smart-playlists.md)
share a query evaluator and return stable track lists.

### Stage D: final topology

After musikcube and in-tree plugins migrate:

- Remove the legacy C API and C++ plugin binary contract.
- Make the C ABI shared library the normal musikcore target.
- Remove the experimental library name.
- Assign ABI major version 1 and platform library version metadata.
- Retain old consumer and plugin fixtures as compatibility tests.

## High-level components

### Shared ABI foundation

One installed foundation header defines:

- Symbol visibility and calling conventions.
- ABI versions and feature discovery.
- Fixed-width results and enum representations.
- Errors and UTF-8 string views.
- Sized structures and slices.
- Common audio formats and buffer views.

### Public runtime

The application-facing runtime owns:

- Context creation and shutdown.
- Request IDs and cancellation.
- Request dispatch, wakeups, and callback-based notifications.
- Library queries and metadata pages.
- Track lists and async cache windows.
- Playback and queue commands and snapshots.
- Indexer and settings.
- Advanced audio handles where justified.

The default context starts the complete engine. Callers can select a fixed set
of Library, Plugins, Indexer, and Playback services at creation; prerequisite
expansion starts Library and Plugins for either Indexer or Playback. Playback
does not require indexing. An explicit empty set retains request processing
for local libraries opened by that context and explicit remote sessions. See [the lifecycle contract](musikcore-c-abi-design.md#context-and-runtime-lifecycle)
and [ADR-0004](../adr/0004-runtime-ownership-and-resource-lifetimes.md).

Explicit URI player resources can be constructed within a Plugins-only context,
without Library or Indexer. Their transport lifetime ends at explicit destruction
or context shutdown; library playback remains a separate origin-bound contract.
See [ADR-0005](../adr/0005-media-services-and-resource-ownership.md).

### Plugin loading and ownership

Use one C plugin architecture in the replacement engine:

- `PluginRegistry` discovers libraries, identifies the C entry point, initializes
  candidates transactionally, and owns accepted plugins for the engine session.
  It also provides copied metadata and non-owning capability lookup.
- `Plugin` owns one library's tables and per-plugin state. All family instances
  and their calls finish before registry teardown.

Draft the shapes for every family together. Then build the registry,
empty optional-family behavior, and the loadable `nullout` C plugin before proving
one representative per family and converting the rest. The replacement engine
has no runtime fallback to the old C++ SDK; the preserved branch is the working
fallback during reconstruction. Missing optional families are ordinary supported
states. Missing decoding/encoding support reports unsupported operations.

Factories register before application services are bound. Instance creation
receives scoped typed services; active integrations start after their required
services are ready. Stop integrations, interrupt I/O, drain scoped host callbacks,
join workers, and destroy instances before final registry teardown. Private C++
wrappers may simplify calls internally, but do not implement the former SDK as a
compatibility layer. See
[ADR-0006](../adr/0006-c-provider-bootstrap-and-unload-lifetime.md).

### C++ wrappers

The application wrapper provides RAII handles, strings, spans, errors, and
event dispatch suitable for musikcube. The provider wrapper optionally lets
C++ plugin authors implement friendly classes while exporting only C function
tables.

The wrappers are header-only source conveniences over the C contracts.

### Test harness

The test harness provides:

- A separately compiled C application.
- Pure-C fixture plugins.
- Temporary data and plugin roots.
- Deterministic media streams, decoders, and outputs.
- Event waiters with deadlines rather than sleeps.
- Sanitizer and fault-injection configurations.
- Installed-artifact and package tests.

## Sequencing

1. Establish tests, C ABI primitives, and an experimental shared façade without
   changing the Windows production application's static linkage. These are
   already implemented to varying degrees; the LLD tracks the remaining gates.
2. Finish the core C API foundation gate. Validate the existing contracts and
   native binary boundary before adding feature families or migrating more
   application functionality.
3. Complete the core application API and migrate musikcube in tested vertical
   slices. Each slice includes C contracts, header-only wrapper support, and
   real application consumers. Remove private application dependencies and the
   temporary library/playback binding adapters as public ownership replaces them.
4. Validate the migrated application and shared library on supported platforms,
   including installed consumers, runtime paths, dependency scans, and staged
   application smoke tests. This establishes core release-candidate quality.
5. Only then replace the plugin architecture on its own branch. Draft all C
   interface shapes first and establish the session-owned registry and empty/null
   behavior. Replace each family's loading, factory, and engine ownership path
   together, beginning with outputs; keep unmigrated families usable on their
   existing contracts. Prove representative providers with boundary fixtures
   before backfilling each family. Remove the former SDK after the last family
   migrates; do not add compatibility exports to converted plugins.
6. Complete consumer/plugin packaging and compatibility validation, remove
   transitional implementations, and freeze ABI v1 after both surfaces have
   proven real consumers. Core release-candidate quality does not freeze ABI0.

The LLD retains stable task IDs and historical phase numbers for tracking.
Those numbers do not authorize starting a provider phase before step 4.

## Windows-specific strategy

The Windows migration first isolated ABI0, then moved both production frontends
to the shared DLL.

- Establish the minimal C ABI boundary before switching the Windows production
  core from static linkage to a DLL.
- Build the experimental façade under a distinct name while musikcube continues
  using the static implementation.
- Export only functions explicitly marked by the C ABI; do not enable automatic
  export of all C++ symbols.
- Generate and test the import library through an external C target.
- Keep allocation and destruction within the originating DLL or executable.
- Test supported Debug and Release configurations independently.
- Ensure the experimental DLL and legacy static core are never present in the
  same process.
- Switch musikcube to the DLL only when the migration build uses no private
  static implementation symbols.

## Risks and mitigations

### Duplicate core state during migration

Risk: an executable links the private static implementation and loads the new
shared façade.

Mitigation: distinct targets and output names, explicit link-graph checks, and
a runtime diagnostic guard in experimental builds.

### Premature ABI freeze

Risk: early bindings make incomplete structures permanent.

Mitigation: use ABI version 0, require musikcube and a production plugin to
dogfood both surfaces, and freeze only after package tests pass.

### Wrapper-driven API leakage

Risk: the C API recreates internal C++ classes and inherits their lifetime
problems.

Mitigation: design around commands, snapshots, pages, request IDs, and events.
Review public operations by use case rather than internal class parity.

### Async regressions

Risk: C wrappers make track retrieval synchronous and degrade scrolling.

Mitigation: make cache windows and completion callbacks part of the first metadata
slice; benchmark the migrated list view before expanding migration.

### Plugin unload and callback races

Risk: a provider function table outlives its dynamic library.

Mitigation: keep DLLs loaded for the engine session. Stop new work, finish calls
and callbacks, join workers, and destroy instances before registry shutdown.
The registry unloads on its owner thread without per-plugin leases or waits.

### Cross-runtime allocation defects

Risk: one module frees memory allocated by another.

Mitigation: explicit destroy functions, caller buffers, parent-owned views, and
host-provided audio allocation. Exercise mismatched-runtime configurations on
Windows.

### Real-time regressions

Risk: provider abstraction adds allocation, locking, or copies to audio paths.

Mitigation: define real-time-safe tables, use host-owned mapped buffers, add
debug instrumentation, and test frame flow through deterministic outputs.

## Success criteria

The modernization is complete when:

- musikcube uses the public C ABI exclusively through its C++ wrapper.
- A separately built C application can use the installed shared library.
- A separately built pure-C plugin can provide a decoder through the installed
  SDK.
- In-tree plugins no longer exchange C++ interfaces with the host.
- Public async behavior preserves nonblocking list and playback behavior.
- PCM data does not require an ABI-induced copy.
- Windows, macOS, and Linux contract and integration suites pass.
- Sanitizers pass lifecycle, cancellation, and plugin unload tests.
- Staged package tests pass outside the source tree.
- ABI version 1 compatibility is enforced by older consumer and plugin
  fixtures.

## Architectural decision records

Each record explains one choice, the alternatives we considered and what
the choice means for callers. Start with the question closest to yours.

### Application and plugin interfaces

- [0001 · Why do apps and plugins use C when the engine uses C++?](../adr/0001-c-abi-and-core-first-refactor.md)
- [0002 · Will my callback still run if I cancel the request?](../adr/0002-dispatch-cancellation-and-shutdown.md)
- [0004 · Who owns services, library views and requests?](../adr/0004-runtime-ownership-and-resource-lifetimes.md)
- [0006 · When is it safe to load or unload a plugin?](../adr/0006-c-provider-bootstrap-and-unload-lifetime.md)
- [0011 · Can I add a field without breaking existing callers?](../adr/0011-abi-layout-and-event-payloads.md)

### Libraries, search and editing

- [0003 · Which parts of a search result can change after an edit?](../adr/0003-origin-bound-results-and-paged-metadata.md)
- [0008 · What happens if an index scan stops halfway through?](../adr/0008-indexer-source-identity-and-checkpoints.md)
- [0009 · What happens to a running query when the filters change?](../adr/0009-library-scope-query-lifetime.md)
- [0012 · How does a background tab know when to refresh?](../adr/0012-library-status-and-observers.md)
- [0014 · What survives a disconnect, and what gets retried?](../adr/0014-remote-library-reconnection.md)
- [0015 · When does a smart playlist update its contents?](../adr/0015-track-predicate-queries-and-smart-playlists.md)

### Playback and media

- [0005 · How do apps, playback and transcoding share streams and decoders?](../adr/0005-media-services-and-resource-ownership.md)
- [0007 · Who stops a worker after playback moves on?](../adr/0007-playback-threading-model.md)
- [0010 · Which device receives a playback command?](../adr/0010-playback-destination.md)
- [0013 · How does the app restore the right queue after a restart?](../adr/0013-playback-session-identity.md)

### Updating a decision

Follow the [repository ADR rules](../../AGENTS.md#testing-review-and-decisions).
Lead with the technical decision, then show a small example. Explain what
a caller will notice and why the alternatives fell short. Use the
[testing design](testing-design.md) for test strategy and the
[task plan](musikcore-c-abi-lld.md) for progress and verification.
