# Android remote playback protocol upgrade

Status: implemented. The Android instrumentation suite exercises authentication, absolute commands, overview replies and broadcasts over a loopback WebSocket.

## Compatibility decision

Gate Android remote control on the server's authenticated WebSocket API version. Version 22 uses `queue_version` for queue reads and edits. Version 21 introduced the new playback overview contract. Version 20 sends the player state under `state`, while the current Android reader expects `playback_state`. An old Android client talking to a new server also expects the old field. Document the supported pairing in release notes and direct old clients to upgrade.

## Implementation and acceptance

- [x] Capture the server API version from the authentication response in the Android WebSocket service. Clear it when that connection ends. Treat a missing or invalid version as unknown. Re-evaluate on every reconnect.
- [x] In the playback destination selection and persisted-mode restore paths, enable remote control only for a compatible authenticated server. Surface the reason if unavailable. Keep remote browsing and streaming available when supported independently.
- [x] Verify the Android overview reader consumes `playback_state`, distinguishes it from `stream_state`, and updates the player on both the initial reply and subsequent broadcasts. A successful command reply alone should not change the displayed state.
- [x] Test Android against v22, v21 and v20, a missing version, and a reconnect from a compatible server to an incompatible one. Verify the supported pairing controls the server and the unsupported pairing sends no playback commands.
- [x] Document the old-client/new-server limitation. An already released Android client cannot acquire the new version gate without updating.

[Android WebSocket service](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/websocket/WebSocketService.kt) · [Android remote player](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/playback/impl/remote/RemotePlaybackService.kt) · [Native playback protocol](musikcore-remote-playback-lld.md)
