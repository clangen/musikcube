# ADR-0017. Library status, identity and playlist subscriptions

Status accepted

## Context

A UI can browse one library while editing a playlist in another. The selected
library alone cannot tell a background tab which controls to offer or when to
refresh. Filtered views of one library can use the same track and playlist IDs.
A different library may use the same numbers for unrelated items.

## Decision

Read a view's status with `mc_library_read_status()`. Keep
`mc_context_read_library_status()` for the selection, including a configured
server that has no connected view. A named set of capability bits describes
what a view supports. Connection state describes availability. A disconnected
remote view keeps its capabilities. Its results and IDs remain usable
after reconnecting to the same database, as described in
[ADR-0019](0019-remote-library-reconnection.md).

Use `mc_library_is_same()` to check whether two views share IDs. Aliases,
views sharing a local writer and views sharing a session and database match.
Independent lazy readers have distinct identities. Filters do not affect
identity. Rust keeps a reference to the originating library with scoped IDs.

Choose the source of playlist notifications at registration. A library handle
pins the subscription to that library. A null handle follows the context
selection. The context supplies the dispatcher in both cases. Only local
writers currently publish playlist changes. Publish only after commit and
capture the listeners at publication for both forms of subscription.
Choosing listeners at dispatch time could replay an earlier edit to a
new subscriber. A failed commit leaves no event to deliver.

Selection changes belong to the
context, scan progress to the configured indexer and connection events to the
remote session.

## Alternatives and rationale

Following selection for every listener loses edits in background tabs. Polling
each view increases work while idle. Separate registration functions would
duplicate the callback and lifetime contract. Comparing handle addresses
rejects aliases, while comparing filenames makes lazy opens depend on file
access and cannot identify remote connections.

## Consequences

A pinned subscription or a Rust ID can extend the lifetime of a writer.
Release them when leaving a library. A slow dispatcher can accumulate pending
notifications. The dispatcher must deliver changes already made even when
its ordinary post queue is full. Unregistering suppresses queued callbacks.

Adding a field to `mc_library_status` and changing the listener signature
requires rebuilding applications and bindings together.
