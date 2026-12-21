# Android Compose implementation tasks

**Status** — In progress. The launcher opens the Compose host. The HLD defines the design tenets. Record architectural decisions as numbered records under `doc/adr/musikdroid/` and link them from the HLD. Keep implementation steps and verification results here. [High-level design](android-compose-hld.md)

## First working flow

- [x] Enable Compose, Material 3, Navigation 3, and serialization in the Android app module. Build and launch Home in the single Compose host with system light and dark themes and rotation enabled.
- [x] Implement the URI router and restorable layer state. Unit-test URI round trips, library-scoped album IDs, rejection before mutation, and repeated visits to one destination. Send UI, system, and predictive Back through the same router.
- [x] Implement Home and Browse with direct category shortcuts. Switch categories several times and verify that one Back from the visible Browse page reaches Home. [Layered URI navigation](../adr/musikdroid/0001-layered-uri-navigation.md)
- [x] Open an album from Browse with a real scoped library request. Verify rotation retains the request, entry removal cancels pending work, and returning to Browse restores the selected category and scroll position.
- [x] Open playback above album detail. Bind Queue to the selected playback service and exercise a dismissible overlay. Verify Back dismisses the overlay, then playback, then album detail, then Browse. Confirm the same return path after reopening Queue.
- [ ] Wire page-specific forward and reverse transitions with shared Material defaults. Check outgoing and incoming pages at each layer boundary, canceled predictive Back, and disabled animations. Trace the album-to-playback transition on a hardware-accelerated device and check that transform-only frames avoid repeated page composition and measurement.
- [ ] Exercise the flow in portrait and landscape, in light and dark mode, and after recreation and process death. Check touch feedback, focus, large text, reachable controls, restored history, and uninterrupted service playback during Activity recreation. Review the interaction and compare code added and retired for the slice.

## Remaining features

- [x] Add submitted album search and preserve its query and results through drill-down. Exercise both in-app search and Android search delivery.
- [x] Add Artists → Albums → Tracks, an offline track list backed by the local library, and playback of cached audio.
- [ ] Finish remaining categories. The all-tracks view pages through the library and plays the selected row. The playlist flow already handles repeated track IDs and plays the selected occurrence by its position. Playlist editing is a separate task.
- [ ] Implement queue management, playlist editing, and download actions. Define download lifetime during design. Test external queue changes, edit restoration, cancellation, and partial-file cleanup.
- [x] Configure the active server from a Compose overlay, including host, control and media ports, TLS, and password.
- [x] Expose saved connection profiles, certificate validation, streaming and display preferences, diagnostics, server output settings, and remote EQ in the Compose host.
- [ ] Verify server output and EQ changes and audible playback handoff against a live installation.
- [ ] Route launcher, notification, and supported search entry through the host. Check cold and warm entry plus ongoing media controls with the UI closed.
- [ ] Remove superseded Activities, fragments, task runners, mixins, and unused dependencies as their final callers move. Verify the merged manifest, build and lint the app, and run the navigation and playback flows on API 27 and the current target.


## Remote playback compatibility

**Remote control requires an authenticated WebSocket connection with API
version 22 or later.** The [Android WebSocket service](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/websocket/WebSocketService.kt)
clears the version on disconnect and checks it again after login. This applies
both when the user selects Remote and when the app restores that choice.

Version 22 supplies `queue_version` for reads and edits. Version 21 introduced
`playback_state` in the overview, replacing version 20's `state`. Older Android
clients that expect the old field need an app update. If the version is missing,
invalid or too old, explain why remote control is unavailable. Browsing and
streaming can still work independently.

The [remote player](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/service/playback/impl/remote/RemotePlaybackService.kt)
reads `playback_state` separately from `stream_state` on the initial reply and
later broadcasts. A successful command reply alone leaves the display unchanged.

The [loopback instrumentation test](../../src/musikdroid/app/src/androidTest/java/io/casey/musikcube/remote/RemotePlaybackProtocolTest.kt)
checks absolute commands, overview replies and broadcasts. It exercises version
22, versions 21 and 20, missing and malformed versions, and a reconnect to an
incompatible server. Only the compatible connection sends playback commands.
The live-device checks above remain separate.

See the [native wire protocol](musikcore-remote-playback-lld.md#observation-reads-and-the-wire-protocol).

## Restoring library screens

At login, `RemoteEnvironment` checks `library_uuid` against the same lowercase
version 4 UUID format as musikcore. Without a valid UUID, it generates a
temporary ID for that login. Older Android releases derived a version 3 UUID
from the server address. Those URIs still load into the router, but their IDs
cannot match either kind of new ID.

`MetadataQueryModel` checks the saved ID before requesting the title or rows
of an album, artist or playlist. Browse can always query the current library.
See [Android ADR-0002](../adr/musikdroid/0002-library-identity-in-saved-destinations.md).

## Verification notes

- Router JVM tests cover the Home anchor, browse category selection, URI rejection, search escaping, repeated album visits, and duplicate notification delivery. Browse-model tests verify that a different library receives no query and that disconnecting retires pending reads and actions.
- On Android 13, `ComposeNavigationTest` verified that a saved album reopens on a different port when the database UUID matches. A replacement database at the original address received no request for the saved album. `RemotePlaybackProtocolTest` covers missing and invalid UUIDs.
- `ComposeNavigationTest` runs the launcher against a controlled WebSocket server. It holds an album request across Activity recreation, then checks return paths through playback, system search, a notification intent, and the connection overlay. `PlaybackQueueScreenTest` covers selection after a same-size queue reorder.
- On API 27, the queue survived landscape rotation, a live system theme change, and a background process kill followed by launch from the existing task. Back returned to Browse, then Home. On API 34, a real edge gesture revealed the underlying page during predictive Back. Reversing the gesture retained the queue. Completing it returned to Browse. Cold launch in dark landscape also displayed Home.
- `BrowseOfflinePlaybackTest` exposed a foreground-service timeout when a short track stopped before the notification debounce elapsed. The service now posts its initial foreground notification at startup. The API 27 regression played a cached FLAC and verified that evicting its file produced a local failure with zero media-origin HTTP requests.
- Client cancellation releases the pending WebSocket callback when the last subscriber leaves. The wire protocol does not cancel work already executing on the server. The device regression first failed on the old callback lifetime.
- The checkpoint debug APK builds. All 10 JVM tests passed. Eight focused device tests passed on each of API 27 and API 34. They include retaining the scrolled album list, playing the second occurrence of a playlist track, rejecting a failed playback handoff, hardware volume keys, and releasing the last WebSocket subscriber. The API 27 run also exercised disabled animations.
- The other seven existing device tests passed on API 27 with their required animation settings. Two legacy slide tests specifically require motion to be enabled. Explicitly restoring the system animator scale to 1 made both pass after the disabled-animation run.
- An isolated API 34 emulator trace of album detail → Queue recorded 16 frame callbacks, 13 render-thread draw frames, two owner measurements, and 11 Compose recomposition sections. This shows that the layout avoided a measurement per frame. The trace does not attribute recompositions to individual pages. Keep physical-device performance review open. A separate check opened and dismissed the server overlay in landscape with a font scale of 1.35.
- The first implementation adds 1,928 production and build lines and removes 1,631 relative to the starting revision (net +297, excluding tests and documents). That measurement preceded removal of the thirteen legacy Activities. The Compose host now handles all Activity entry points. Playlist editing and download actions remain open feature tasks.
- Full debug lint was interrupted after its bidirectional-text detector spent over 12 minutes in source traversal. Lint and audible handoff between a phone and a real server remain open.

The revised Home groups metadata, the queue action, category shortcuts, transport, seek, and playback modes in their original order. A frame capture on API 27 showed the queue sliding over Home and reversing on Back. Five focused navigation and playback device tests passed after the layout change.

An earlier revision used one button to flip between Now Playing and Queue. An API 27 screen recording captured both directions and the stationary output selector. Browse uses swipeable pages and preloads adjacent categories. Focused device checks covered swipe direction, row playback, returning from Settings, restored scroll position, offline FLAC playback, output selection, empty-queue Play, and saved-profile certificate scope. Debug and Release built, and the locally signed Release installed over Debug on the Pixel 3 and cold-launched successfully.

### Compact layout and playback motion

Settings follows the original form order and applies its draft with toolbar Save. The compact transport shows the title and artist/album, and opens Queue when tapped. Home owns output selection. The Back arrow and original menu glyph occupy the toolbar. Common text styles use 1.5 sp smaller type, the toolbar is 52 dp high, and the app keeps Material touch targets.

Both playback faces are composed and measured before the turn. The render layer rotates around its vertical axis, with a placement change at the midpoint. In one API 27 release comparison with an empty queue, four flips produced 33 janky frames out of 159 on the earlier build and 4 out of 169 on the revised build; the 90th percentile went from 20 ms to 10 ms. These observations cover that emulator and fixture. A screen recording confirmed the player rises from the bottom and descends far enough to reveal Home on dismissal.

The connected Pixel reported server 4.0.0, API 21 and SDK 24. Playback requires API 22, which renamed the queue version field. The UI reports the negotiated API separately from connection state. Selecting a playback destination while reconnecting updates the preference; queue commands and transfers still require a compatible connection.

Home now groups transport on a separate surface and puts the Streaming/Remote segmented control in the toolbar. Tapping the artwork opens the player. Play and Pause use the same neutral action style as Previous and Next. The seek thumb is 18 dp tall on an 8 dp track. Library rows use a 52 dp single-line or 56 dp two-line minimum height with a rounded-square track number. Resource names persist with their navigation visit so the toolbar can show an album and artist or a playlist name while rows load, including after Activity recreation.

Long lists share an accessible draggable thumb. Paged track and queue views wait 150 ms for a new visible page range and retain nearby results when scrolling reverses. The focused device test covers ordinary scrolling across a boundary, skipping intermediate page requests, dragging the thumb to the last row, and using the accessibility action to return to the first row.

The transport now lives above the navigation display. The same Previous, Play/Pause and Next controls stay mounted while Home’s seek and mode controls animate closed or open. Home presents server status as plain text.

The playback host owns the selected service snapshot and the current cover request across route changes. Home renders that cover at the largest square its available artwork region supports. A device regression loads a real PNG, pauses further Glide requests in Browse, and checks cover pixels during and after Back. Outside Home, Queue rises over 340 ms. On dismissal, Navigation 3 drives a 280 ms constant-speed translation of the playback graphics layer. The underlying Navigation 3 display stays mounted at full scale while a second display hosts playback and any destinations opened above it. Both displays use the same router. A device test checks the sheet moves down at two intermediate frames, the Browse toolbar stays anchored, and the sheet leaves the composition at the end. The compact transport has a 2 dp top inset above metadata and a 10 dp bottom inset below its buttons.

Home opens Queue directly with a reversible card flip. Other openers retain the vertical sheet transition. The Home cover caption has an 8 dp top gap.
