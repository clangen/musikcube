# ADR-0016. Independent local libraries and request contexts

Status: accepted

## Context

A desktop client may edit several libraries at once and display several
filtered views of one database. A slow query in one tab should leave other
tabs usable. The configured engine also owns settings, plugins and audio.

## Decision

Open local libraries independently of a context. The caller chooses read-only
or read-write access. A read-only open defers file access to the first read.
A writable open may create or migrate the database synchronously. Both calls
are safe on a worker thread.

Each open creates a separate browsing view. Handles obtained from the selected
view share its filters as defined in [ADR-0011](0011-library-scope-query-lifetime.md).
Explicit writable views of the same database share one service and worker.
The configured engine retains exclusive ownership of its configured writer.
A process may run one such engine and multiple request-only contexts.

The caller chooses a context for each submission. It owns the request ID,
cancellation and callback delivery. Disjoint ID ranges prevent accidental
cancellation or waiting across contexts. Explicit handles, selected views,
results and accepted work retain their library. Releasing a context cannot
invalidate another context's work. The dispatcher releases completed work
after the worker has stopped using it, so the final release can join the worker.

Resolve file aliases at open and bind reader and writer to the same file.
Reject writable opens on multiply linked files because SQLite can use separate
journals for the same database. Check the schema and version before changing
persistent settings. Rejection preserves schema and data. SQLite may
checkpoint a journal on close.

## Alternatives

A writer per context made opening a second library require another event loop
and tied the database lifetime to that loop. A directory in context options
also coupled application startup to storage. Sharing one worker across
libraries allowed a blocked read to delay every tab. A separate factory for
each access mode made sense while only writers required a context. Both modes
now have the same calling convention, so one named choice is sufficient.

## Consequences

One dispatcher can serve many views. A blocking callback still delays other
callbacks on that dispatcher. An application can use multiple contexts when
it needs independent delivery. Releasing a tab's handle does not close a
database while a result or selection retains it. Keep open databases in
place. Moving, deleting, replacing or hard-linking one while open is
unsupported. Ordinary queries do not recheck filesystem identity.
