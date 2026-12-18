# ADR-0019. Remote libraries across reconnects

Status accepted

## Context

A network interruption should not force a tab to discard its filters,
search results or queue. The server at the same address can also start
serving a different database with overlapping numeric IDs.

## Decision

A remote session uses the authenticated database UUID to recognize its
library across reconnects. After reconnecting to the same database, keep
using the library handle, filters, playlist and source IDs, track references,
track lists and local playback queue. Each independently opened view still
has its own filters and metadata cache. Aliases share them.

A successful login to a different database permanently retires the old
handles and results, even if the original UUID returns. Open a new library
in an explicit session. The configured server starts a fresh view
automatically. Failed logins do not change the database identity. Separate
sessions remain independent even if they advertise the same UUID.

The transport checks the connection when submitting a request. A disconnect
ends outstanding WebSocket requests. Reconnecting never resubmits them.
An independent HTTP artwork request can finish across a reconnect to the
same database.
An edit that lost its reply can report `MC_ERROR_OUTCOME_UNKNOWN`.
Check the server's state before deciding whether to retry.

## Alternatives and rationale

Following the server address alone could apply an edit to the wrong track.
Binding every result to a socket would require callers to reconstruct state
after every outage. Instead, results keep their existing library. The session
records changes of database identity separately from socket replacements
so even inactive tabs observe a switch away and back.

## Consequences

Retained results keep their original membership and ordering. Read metadata
again to see edits or repeat a search to see membership changes. A network
interruption can stop audio. The local queue remains visible offline. The user
can resume playback after reconnecting. A different database invalidates the queue.
Remote playback controls still require a current server queue revision.

The C API and ABI are unchanged. The wire protocol uses the authenticated
UUID introduced in [ADR-0018](0018-playback-session-identity.md).
