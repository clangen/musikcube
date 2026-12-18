# ADR-0018. Queue ownership and playback session identity

Status accepted

## Context

A listener can start an album in one tab and browse other libraries while it
plays. Different databases routinely assign the same numeric ID to unrelated
tracks. Previously a remote queue was saved in the configured local database.
The position and row lived in separate application settings. Restart could
resolve those IDs against the wrong database.

## Decision

The local playback service owns a single queue. Its source is independent of
the browsing selection and playback destination. Play now adopts the supplied
tracks' source. An empty stopped queue can adopt a source on insertion. A
stopped queue can also be replaced. Reject edits that would mix sources or
retarget active playback with `MC_ERROR_LIBRARY_MISMATCH`. A tab switch alone
keeps playback and positional snapshots valid.

Create one persistent version 4 UUID per database inside its schema
transaction. Send it in the authenticated server environment. Require it
before exposing a remote library. A UUID identifies a database across restarts.
Within the same session, [ADR-0019](0019-remote-library-reconnection.md)
defines how retained results and queues survive a reconnect.

When saving sessions is enabled, store the database UUID, ordered IDs,
active row and position in seconds together in a private playback session
file. Replace the file atomically on shutdown. The daemon and UI share
application settings and can save them independently, so an older UI settings
snapshot must never contain the queue.

Restore only when a matching source becomes available. The configured local
database is available at startup. A configured remote must authenticate.
The app supplies an explicit view by selecting it. An explicit local view
verifies IDs on its library worker. The playback dispatcher installs the
queue and starts playback only if the request is still current. Session
restore never opens a path, starts a connection or stores credentials.

## Alternatives and rationale

Saving inside each library requires a writable database and ties application
state to shared music. Matching by directory or address cannot detect a
replacement database. Restoring by numeric ID alone can play unrelated music.
The old queue lacks a source UUID, so migration discards it.

## Consequences

An unavailable source leaves the queue empty and its saved session pending.
Stopping, clearing or starting a new queue supersedes pending restore.
An empty insertion, failed verification or exit during metadata lookup or
buffering leaves the saved session intact. Local restore skips deleted rows
and resumes only if the exact saved occurrence survives. Remote playback on
this device still needs a live remote session.
The remote server owns its own playback destination and session.

A byte-for-byte database copy carries its UUID. Treat copies as the same
database for session restore. Independently edited copies need separate
identities before sharing an application profile. Live queue edits continue
to compare the actual writer or the remote session and its database.
