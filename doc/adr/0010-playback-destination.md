# ADR-0010. Selecting the playback destination

**Status** Accepted

**The app chooses which playback service to control separately from the
library it browses.** All playback handles and subscriptions from that
context follow the chosen destination.

For example, you can browse a server and listen through your own device,
or use the same controls to change what plays on the server. Switching
between those controls leaves both players running.

## Which service receives a command?

The app selects local playback or an authenticated server. If several servers
are connected, the app identifies the one it wants by its library. Opening a
different library in the browser leaves the destination alone.

Plugins keep their original engine. This matters when the app also runs a
server. While the app controls another server, its own server continues to
take new tracks from its local library. In local playback mode, new tracks
come from the browsed library.

## What does a successful remote command mean?

The client accepted the command for sending. The server's next update tells
the app what actually happened. After reconnecting, the client requests a
fresh snapshot and never resends the old command.

A queue position belongs to one destination and one queue revision.
The server handles edits in arrival order. If the revision is stale, the
client refreshes the queue so the user can decide whether to try again.

A track can survive a [reconnect to the same database](0014-remote-library-reconnection.md).
A WebSocket request stays with its original connection. Switching destinations
preserves the [source of each queue](0013-playback-session-identity.md).

## Why share one set of controls?

Separate remote methods would make every button and shortcut decide where
to send the command. Waiting for a reply would block the app and still leave
the outcome uncertain if the reply went missing.

The app can control a server without opening an audio device. Its device
settings, audio effects and visualization continue to apply locally.

See [remote playback](../design/musikcore-remote-playback-hld.md).
