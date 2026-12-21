# ADR-0021. Share track predicate queries between search and smart playlists

Status — proposed for the experimental SDK.

## Context

Search, editor match counts and playback need the same comparisons and ordering.
A user may edit a playlist from a view filtered to different sources, or after
a scan has removed its last custom field. A change to a rating must leave an
already populated queue stable.

## Decision

Expose `mc_track_predicate_query` through the C ABI. Its predicate is a bounded
preorder tree. Field types own their operators and operand limits. Discovery
returns names separately so a missing custom key can still use the text tests.
The library owner validates and evaluates the query. Schema discovery and
predicate queries both take an optional playlist owner. Omit it to use the
browsing scope. Editors supply the intended owner and read the resulting
track count without fetching metadata. This keeps the scope consistent with
saved execution and avoids a dedicated preview operation.

Keep playlist IDs, listing, playback and snapshots shared across kinds.
A smart playlist persists a versioned definition and revision. Opening it
evaluates the definition at one instant and returns an ordinary track list.
Reject direct membership edits in the same transaction as the attempted
write. Save the name, source and definition in one transaction using the current
revision. A standalone rename advances the same revision so a stale editor
cannot overwrite it.

## Alternatives and consequences

Persisted membership would require tracking every dependency, including the
passage of time, before the first release. Evaluating on open keeps storage
small and makes the refresh point explicit. A fixed copy remains available.

A separate listing API could preserve the old entry layout. The experimental
ABI permits changing the entry before freeze, so the existing listing gains
a kind and consumers rebuild together. Schema 16 requires an updated writer.
The 4.0 remote contract requires a playlist kind on every listing entry.
The schema exposes editor choices and numeric operand ranges. Core enforces
query size and nesting limits when accepting and decoding queries.

See the [query design](../design/musikcore-track-predicates-and-smart-playlists.md)
and [playlist ownership](0011-library-scope-query-lifetime.md).
