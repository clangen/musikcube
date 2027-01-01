# ADR-0013. Queue ownership and session restore

**Status** Accepted

**Local playback owns one queue. Each entry identifies its own library.**
Browsing another library or changing the
[playback destination](0010-playback-destination.md) leaves the queue alone.

Two databases can both contain a track numbered 42. If you replace the
queue while A's track 42 is playing, B's track 42 must never take its place.
The original track can finish even if the new queue contains only B's tracks.

## What identifies a track during playback?

Use the [live library](0012-library-status-and-observers.md) and track ID
together. Assign each occurrence its own token so moving one copy of a
track leaves other copies alone. Queue revisions let callers detect edits
made after they took a snapshot.

The playback service keeps the track and library with each stream.
Starting the same occurrence twice produces two stream IDs. This lets the
service ignore a late event from the first start even if both streams use
the same URI. Looking up the track again by position or URI could attach
the wrong metadata after an edit.

## What survives a restart?

Save each database's permanent identifier (UUID), the ordered entries,
the resume index and the position together in one private file. Replace
it atomically at shutdown. A path or server address can stay the same
after the database changes. Remote servers supply the UUID at sign-in.

A copied database carries the original UUID. Opening both files for writing
in one context would make a saved queue ambiguous. Reject the second open
before committing migrations. Reopening the same file through another path
shares the writer.

Saving in the library would require write access and put private state in
shared data. Splitting the queue across app settings and the database let
the UI and daemon overwrite parts of each other's state.

## When does restore run?

Show the saved queue immediately. Entries stay unavailable until their
libraries open. Waiting for every library would let one offline server
delay the whole queue. Playback skips unavailable entries and the service
notifies listeners when more entries become available.

Restore never opens a saved path, stores credentials or starts a connection.
Stopping cancels automatic resume. Clearing or replacing the queue also
prevents a late library reply from restoring old entries.

See [queue operations and restore](../design/mixed-library-play-queue.md)
and [reconnecting during a session](0014-remote-library-reconnection.md).
