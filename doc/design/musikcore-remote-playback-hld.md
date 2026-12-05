# One playback API for streaming and remote control

[Architectural decision on playback destinations](../adr/0013-playback-destination.md)

Status — draft for maintainer review. The [low-level design and acceptance plan](musikcore-remote-playback-lld.md) describes the proposed SDK migration and protocol. The [C ABI foundation gate](musikcore-c-abi-lld-foundation.md#core-c-api-foundation-gate) governs implementation.

## What the listener chooses

The library selector answers “which library am I browsing?” A separate **Playback destination** selector answers “which machine makes sound?” **Local** is the default and plays on this device, including tracks from a remote library. **Remote** addresses the existing player on a chosen server. The app calls `ConfigurePlaybackDestination(Local | Remote)` once on its context when the setting changes. Every transport button, queue view, shortcut and library play action uses the same `mc_playback` handle, C++ `Playback` wrapper, state events and results in both modes.

| Library being browsed | Playback destination | What happens |
| --- | --- | --- |
| Local | Local | The client plays local tracks through its own queue, decoder, DSP and output. |
| Server A | Local | The client plays tracks from A through its local engine. A can supply media over HTTP. |
| Server A | Remote (A) | A plays an ordered result from that connection on its own output. Controller clients see the same server queue and transport. |
| Local or server B | Remote (A) | The same playback API monitors and controls A. Playing a result from an incompatible origin fails before submitting its IDs to A. |

Changing the destination attaches to the destination's current state. It sends no stop, play, queue transfer or seek to either machine. On connection loss the UI continues to identify the chosen server and shows its availability. While playing locally, switching the browsed library can stop local audio and reset its queue. While controlling a server, browsing changes only the library used for queries. An embedded server continues to take new tracks from its local library. [Managed selection](../../src/musikcore/runtime/ContextManagedServices.cpp) · [Local playback](../../src/musikcore/audio/LocalPlaybackService.cpp) · [Library routing](musikcore-remote-library-proposal.md)

## One context owns the playback destination

Keep the existing application-facing `mc_playback` and `Context::GetPlayback()`. All playback handles from one context follow its selected destination, including handles acquired before a switch. Internally the context chooses the local engine or an authenticated WebSocket connection. A caller-owned remote session serves GUI clients with saved servers. The managed default remote serves the TUI without reconstructing credentials or changing the selected library. An explicit-session controller can run on a production context with `MC_SERVICE_NONE`, without a local audio engine. [Current context](../../include/musikcore/context.h) · [Explicit sessions](../../src/musikcore/api-impl/sdk/remote-session.cpp)

```text
Library selection ────────────── Library ───── local or remote library queries

Playback destination ───┐
                 ▼
TUI / GUI ── Playback ─── Local ───────────── client engine ─► client output
                 └─────── Remote ──────────── WebSocket ─► server engine ─► server output
                  ▲                                            │
                  └── context dispatch ◄── state and replies ───┘
```

The server and host media-key plugins always act on their host's engine. This includes a server running inside a client whose own UI controls another server. An incoming command must terminate at the local engine and a broadcast must describe that engine. Preserve this distinction in the provider service contract. Applications see only the context-selected playback interface. [Host provider service](../../include/musikcore/plugin/playback-remote.h) · [Server dispatch](../../src/plugins/server/WebSocketServer.cpp)

## Common behavior, including failure

- **Commands.** Pressing Next makes one call and returns immediately. Local mode applies the command through the existing engine and returns its immediate result. In Remote mode success means the SDK accepted the command for best-effort delivery to that server. Both modes report what actually happened through ordinary playback and queue events. A dropped connection can leave the effect of Next unknown. The SDK never replays it.
- **Observation.** Reads return a coherent ready sample without network I/O. The local engine samples its playhead. A remote client estimates from an ordered authoritative sample and periodically corrects while playing. Widgets use identical units, metadata access, notifications and availability states. A disconnected target cannot masquerade as stopped or expose an old sample as current.
- **Queue and library actions.** Queue pages and edits identify ordered occurrences, including duplicates, in a destination-bound queue revision. Both backends reject stale actions. Library actions take origin-bound track/result handles. Displaying the server's current track remains possible when its library origin is unavailable to the client.
- **Switching.** Each selection has a generation. Commands already handed off stay addressed to their original destination. Old observations and queue handles cannot control or repaint the newly selected player. Changing the destination requires no resubscription or new playback handle.

Preserve synchronous-shaped controls such as `mc_playback_control()`, `Playback::Control()` and `Playback::Play()`. Their result reports what the SDK can know when the call returns. It makes no promise that audio has started or that a remote action arrived. No network reply is awaited and the UI never advances its authoritative state on a send. The local engine keeps its existing immediate behavior. The same command methods can therefore be used by application widgets and by a provider pinned to its local engine. Data reads that require a page across the network can continue to use the SDK's async read contract. [Current playback API](../../include/musikcore/playback.h) · [Dispatch and request lifetime](../adr/0002-host-dispatch-and-request-lifetime.md)

## Existing protocol and delivery scope

Android already switches between streaming playback and remote control behind a playback-service interface. Its remote implementation requests an overview, consumes broadcasts and estimates position between samples. The server implements transport, play-by-result and queue reads. Native `WebSocketClient` handles authentication, keepalive and serialized library queries today. Extend that connection to support playback commands and subscribed state. [Android playback factory](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/playback/PlaybackServiceFactory.kt) · [Android remote](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/playback/impl/remote/RemotePlaybackService.kt) · [Native client](../../src/musikcore/net/WebSocketClient.cpp) · [Server](../../src/plugins/server/WebSocketServer.cpp)

First prove shared transport, position, now playing and same-origin play-result behavior. Follow with revision-checked queue browsing, play and edits through the same public API. Ship Remote mode as a normal app mode after the existing supported library-player interactions pass the parity suite. The UI can use common availability information while connecting and show the same error path for a failed action. Device administration, visualization, process-local DSP settings, URI players, queue handoff and multiroom synchronization have separate ownership and remain outside this feature. An old server without the negotiated contract can still supply the library and stream audio under the existing compatibility policy.

## SDK consumers

The TUI's transport, now playing and global shortcuts already retain playback handles. They can retain those handles through a switch. Keep their existing command calls and make transport and queue rendering follow observed state after each input. In the sibling `musikcore-bindings` repository, the Rust egui library controller already owns a remote session and pumps context dispatch. It attaches the session's library to its context, chooses the playback destination and uses the common safe Rust playback type thereafter. WTL follows the same pattern with C++ `Playback`. Neither frontend chooses a backend at each command. [TUI transport](../../src/musikcube/app/window/TransportWindow.cpp) · [TUI shortcuts](../../src/musikcube/app/util/GlobalHotkeys.cpp) · [Rust library controller](https://github.com/clangen/musikcore-bindings/blob/main/rust/example/src/catalog.rs) · [WTL controller](https://github.com/clangen/musikcore-bindings/blob/main/cpp/wtl/window.cpp)

## Alternatives and tradeoffs

| Alternative | Tradeoff |
| --- | --- |
| Separate local and remote application handles | Preserves today's local ABI at the cost of backend selection, differing command guarantees and duplicated behavior in every consumer. |
| Wait for a terminal server reply on every command | Waiting for a server acknowledgement blocks the UI dispatcher. Queueing the command and rendering observed state matches the interaction on a handheld remote. |
| Add request IDs and terminal callbacks to each public command | This adds ownership, cancellation and error handling to every button. If a future consumer needs confirmed execution, evaluate that specific use case. |
| Replace each widget's handle when the destination changes | A forgotten shortcut can control the old machine. A context-owned selection updates existing handles and observers in one place. |
| Require a new connection or client plugin | Adds authentication, lifecycle and packaging work while the managed service and explicit sessions already own usable sockets. |
| Provide a reduced mode on older servers | Unversioned snapshots, toggle-only commands and unguarded queue indices cannot meet the common contract. Supporting a subset would require an explicit product decision about reduced capability. |

Review the immediate-return contract, wire capability, queue paging and switch semantics before implementation. The [LLD](musikcore-remote-playback-lld.md) lists the proposed signatures, compatibility impact and evidence required for release.
