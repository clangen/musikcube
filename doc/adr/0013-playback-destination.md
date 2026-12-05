# ADR-0013 — Select the playback destination at the context boundary

Status: accepted

## Context

A client browsing a server can play its music through the client's speakers or
control the player running on the server. The library selection alone cannot
express which player the user intends to control. A server plugin running in
that same client process must still serve the local player.

## Decision

The application selects its playback destination on the context. Existing
playback handles and subscriptions follow that choice. An application with
multiple connections can supply the server’s library when it selects Remote.
Changing the browser alone leaves that destination in place. The SDK delegates
transport and queue operations to the selected `IPlaybackService`.
`LocalPlaybackService` drives the audio engine. `RemotePlaybackService` implements the
same interface over the authenticated library connection and reads the latest
state reported by the server. Playback handles issued to plugins remain bound to the engine that issued them.

While the application controls a server, its embedded server takes new tracks
from its own local library. In local playback mode, new tracks come from the
browsed library. Changing the destination preserves the playing track and queue
with their original library. An explicit Play can replace both. An insert into
a populated queue requires tracks from the same library as its existing rows.

A successful remote command means the client accepted it for sending. The
server supplies the state the user sees. Reconnecting requests a fresh
snapshot and never replays a command. A queue position is meaningful only
within its captured destination and queue revision. The server processes edits
in arrival order. When an edit names an older revision, the client refreshes
the queue and the user can decide whether to repeat it. A track ID is meaningful
only within its originating library and, for a remote library, connection
generation.

## Alternatives

Separate remote control methods would force every transport button, shortcut
and queue editor to choose its implementation. Waiting for a server reply in
each method would block the application on the network and would still leave
execution uncertain when the reply was lost.

## Consequences

Changing the destination leaves both players running and preserves existing
application handles. A client can control a server without opening a local
audio device. Clients use playback events to redraw as the observed state
changes. Device configuration, DSP and visualization continue to belong to
the machine running the client.
