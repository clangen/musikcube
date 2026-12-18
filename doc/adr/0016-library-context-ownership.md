# ADR-0016. Independent library contexts

Status: accepted

## Context

A desktop client may edit several libraries at once. Each tab needs a stable
selection and a way to stop its tasks without affecting other tabs. The
configured engine also owns shared settings, plugin discovery and audio output.

## Decision

A process can host one configured engine and multiple contexts created with
`MC_SERVICE_NONE`. Open a local writer with `mc_library_open_local_writable()`
or use an explicit remote session. Opening a library and selecting it are separate
operations. Each context dispatches its own completions and owns its shutdown.
Disjoint request ID ranges let wait and cancel reject another tab’s request
without retaining a history of completed requests.

A local writer belongs to its context until shutdown. Reserve one writable
database per context and one writer per database in this process. Reopening
that database in its context returns another handle to the same writer.
Use the existing local service for migration and ordered queries. A managed handle
or track submitted through another context fails before the request starts.

Reject writable opens of files with multiple hard links. SQLite can use
different journals for the same database reached through different names.
Reserve the database after SQLite opens or creates the file and before
changing persistent settings. Bind the reader and writer to the same resolved
file. Initialize empty databases and check for a recognizable library schema
and supported version before migration. Rejection preserves the schema and
data. SQLite may checkpoint an existing journal on close. Deliver playlist
notifications only when the writer is the selected library.

## Alternatives

Putting a database directory in context options would couple a general
dispatcher to local storage and change which services start. Making every
open writable would prevent an inspector from reading a live library and
could migrate a database just to display its contents. Explicit read-only
opens preserve that use case. A single access-mode parameter would require
a context only for writes and give the same call two different threading
and lifetime contracts.

## Consequences

Moving, deleting, replacing or hard-linking an open database is unsupported.
Close it first. Redirecting a directory symlink does not change an open
handle. Each new writer compares its file against the other live writers
once. Ordinary reads and writes incur no extra filesystem checks.

Tabs can share a UI thread and keep separate queues of requests. An application
must dispatch each live context. Releasing a library handle leaves its writer
available to retained results until shutdown. Only the configured engine can
start local playback, plugins and indexing. Explicit server sessions retain
their own connectivity and reconnect rules.
