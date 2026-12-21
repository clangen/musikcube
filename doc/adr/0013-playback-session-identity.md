# ADR-0013. Queue ownership and session restore

**Status** Accepted

**The local playback service owns one queue and remembers which database
supplied it.** Browsing another library or changing the
[playback destination](0010-playback-destination.md) leaves that queue alone.

For example, two databases can both contain a track numbered 42. If you
restart the app while the original database is offline, the queue waits
for that database. Playing track 42 from whichever library opens first
could start something entirely different.

## How do we match a queue to a database?

**While the app is running**, validate edits against the
[live library](0012-library-status-and-observers.md). Starting a new queue
adopts its source. An empty stopped queue can also adopt a source on the
first insertion. Reject edits that mix sources or redirect active playback.

**Across restarts**, use a permanent identifier stored in the database,
called a UUID. Remote servers must supply it when the client signs in.
A path or server address can stay the same after the database changes.

A copied database carries the original UUID. Restore treats the two as the
same database. Give independently edited copies different identities before
using them with the same profile.

## Where is the session saved?

When saving is enabled, replace one private file atomically at shutdown.
It holds the UUID, ordered IDs, current row and position together. The row
distinguishes repeated occurrences of the same track.

Saving in the library would require write access and put private state in
shared data. Splitting the queue across app settings and the database let
the UI and daemon overwrite parts of each other's state. Old queues without
a source UUID cannot be restored safely.

## When does restore run?

Wait for a matching source. Restore never opens a saved path, stores
credentials or starts a connection. Stopping, clearing or starting a new
queue cancels a pending restore.

See [restore behavior](../design/multi-library-handoff.md#phase-3-handoff)
and [reconnecting during a session](0014-remote-library-reconnection.md).
