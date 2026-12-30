# musikcore C ABI modernization: low-level design and task plan

This is the index for the C ABI low-level design and task checklist. The
[HLD](musikcore-c-abi-hld.md) and its ADRs record architecture; the public
headers define the ABI. Task checkboxes in the linked documents record the
implementation and platform evidence, including open gates. A checked task
only covers the scope stated beside it.

The C plugin registry handles discovery. The old C++ plugin factory, entry
points and SDK interfaces have been removed. The [plugin checklist](musikcore-c-abi-lld-plugins.md#retired-c-sdk-interfaces)
records the replacements, test results and platform exceptions.

## Document map

- [Foundation and runtime design](musikcore-c-abi-lld-foundation.md): source and
  build layout, component contracts, testing infrastructure, foundation gate,
  and validation baselines.
- [Core migration tasks](musikcore-c-abi-lld-core.md): decisions and phases
  0–3 and 5–7, including application API and runtime hardening. Complete in
  its recorded scope; deferred work is identified in the checklist.
- [Plugin migration tasks](musikcore-c-abi-lld-plugins.md): plugin architecture,
  provider families, application media APIs, SDK removal and their
  acceptance criteria.
- [Library query scope adendum](musikcore-c-abi-lld-library-scope.md): reusable
  source filtering and its required acceptance before application ABI v1 freeze.
- [Remote playback acceptance](musikcore-remote-playback-lld.md) covers the
  context's playback selector, local and remote controls, and platform verification.
- [Mixed-library play queue](mixed-library-play-queue.md) describes the
  experimental local queue, its per-row library references and progressive
  session restore. Remote playback still accepts only the server's own IDs.
  Local replacement can leave a playing or starting track outside the new
  queue. The Windows acceptance cases are `production.playback_commands`,
  `isolated_contexts` and `backend_parity` under `musikcore.integration.api`.
- [Release and cleanup gates](musikcore-c-abi-lld-release.md): phases 9–10,
  historical next steps, and progress reporting rules.

The checklists include completed work and historical bootstrap evidence. Their
phase numbers do not by themselves establish execution order, and open platform
checks do not become complete merely because implementation boxes are checked.
Do not discard or reclassify a gate without checking its actual evidence.

## Checklist audit

An initial checklist audit compared the migration entries with current source
and Linux integration results after the plugin-boundary cleanup. The C provider catalog, provisional provider shapes, registry cutover,
configuration descriptor, and shared source-manifest tasks are now marked complete with named tests or concrete build wiring.
The TagLib, indexer, MPRIS, and playback-remote entries now record the Linux
checks that passed. Converted Windows DirectSound and visualizer providers are
explicitly distinguished from their still-open native validation.

The remaining unchecked items include ABI-freeze and CI work, platform and
physical-device validation, and deliberate future expansions. Internal SDK
removal is complete; its acceptance evidence is recorded in the plugin LLD. They are not all unimplemented migrations. Historical
staging text and task IDs are preserved for traceability; the checkboxes and
remaining conditions in each entry govern acceptance.

A historical Linux integration run exposed backend parity and isolated audio
fixture failures. Those specific findings were subsequently addressed; consult
the linked task entries for current evidence and remaining limitations.

## Active next steps

1. The [library query scope adendum](musikcore-c-abi-lld-library-scope.md) is
   complete under its maintainer-approved native macOS acceptance exception.
   Complete native Linux/Windows scope revalidation recorded under FIN-008 before
   freezing the application ABI v1.
2. Preserve the named runtime, provider, consumer, and platform acceptance
   checks in the linked task documents; track unresolved failures and missing
   native validation explicitly.
3. Reconcile stale historical checklist entries with evidence as their areas
   are touched. Do not treat the raw number of checked boxes as a release gate.

## Core C API foundation gate

The authoritative [foundation gate and its open exceptions](musikcore-c-abi-lld-foundation.md#core-c-api-foundation-gate)
remain in force.

## Current experimental core contracts

See [current experimental core contracts](musikcore-c-abi-lld-foundation.md#current-experimental-core-contracts).

## Runtime component design

See [runtime component design](musikcore-c-abi-lld-foundation.md#runtime-component-design).

## Library, result, and playback semantics

See [library, result, and playback semantics](musikcore-c-abi-lld-foundation.md#library-result-and-playback-semantics).

### Track predicate queries and smart playlists

See the [predicate query contract](musikcore-track-predicates-and-smart-playlists.md)
and [ADR-0015](../adr/0015-track-predicate-queries-and-smart-playlists.md). The
following checks cover the experimental Windows x64 build.

- [x] Verify five new exports with `musikcore.abi.inventory` and the updated
  playlist array layout with the 64-bit ABI baseline. Rebuild consumers.
- [x] Exercise predicate query bounds, discovery, time cutoffs, literal matching,
  ownership and saved limits with `musikcore.abi.typed_track_queries`.
- [x] Exercise revisions, migration, cancellation, snapshots and write guards
  with `musikcore.integration.api.smart_playlists` and owned C++ callbacks
  with `musikcore.unit.list_completion`.
- [x] Verify metadata replacement with
  `musikcore.integration.plugins.indexer_metadata-rescan`.
- [x] Verify pagination and errors with `musikcore.integration.api.remote_categories`
  and the server round trip with `musikcore.integration.api.remote_audio`.
- [x] On macOS arm64, check that empty text cannot become numeric zero in
  `musikcore.unit.list_completion`. Verify failed copies and appends, duplicate
  keys and malformed remote results in `musikcore.integration.api.remote_categories`.
  Repeat the smart playlist, typed track query, metadata rescan and remote
  audio checks above on macOS arm64.
- [x] On macOS arm64, verify that reads can follow the selected library,
  switching libraries cancels those reads and writes require an explicit
  target in `musikcore.integration.api.smart_playlists`. Check malformed
  row edit replies, duplicate playlist kinds, invalid IDs and unexpected
  preview occurrence IDs in `musikcore.integration.api.remote_categories`.
- [ ] Repeat the integration suite on the other supported platforms.
- [ ] Benchmark large libraries and evaluate automatic refresh separately.

## Shared desktop remote libraries

- [x] Use the typed settings API for TUI, WinAPI, AppKit and egui. The session
  constructor takes `mc_remote_session_options`. The old options type and
  initializer names were removed during experimental ABI development.
- [x] Check invalid profile arrays, tab selection, credentials, independent
  layouts and stale writes in `musikcube.integration.tui.libraries`. Exercise
  startup with `wtl-connections` and Rust with `shared_remote_profiles`.
- [ ] Repeat the desktop integration checks on Linux and run the AppKit
  save, restore and reconnect scenario on macOS.

## Approved execution order

See [plugin execution order](musikcore-c-abi-lld-plugins.md#approved-execution-order),
with its completed and still-open work distinguished in the checklist.

## Related documents

- [Detailed public API and C SDK design](musikcore-c-abi-design.md)
- [Testing design](testing-design.md)
- [Migration journal](../musikcore-migration-journal.md)
