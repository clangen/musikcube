# Android UI migration to Jetpack Compose and Navigation 3

**Status** — Draft for review, December 2026.

## Design tenets

- Call the playback controls the transport in UI code and design documents.
- Host the Compose UI in one Activity and render destinations with Navigation 3.
- Invoke one live filter from the Browse toolbar and carry it across tabs.
- Place compact transport metadata above its buttons. Give the buttons a subtle themed background.
- Keep four ordered layers: Home and browse, detail flows with their own stacks, Queue, then overlays.
- Anchor navigation at Home. Back from Browse always returns directly to Home.
- Return from each layer to the exact screen and position underneath it.
- Route every navigation event through one router. Identify each destination by a canonical URI.
- Give every page forward and reverse enter and exit animations.
- Use text transport controls and the original Back and menu icons in the toolbar. Tap compact track metadata to open Queue.
- Preload adjacent Browse categories and let users swipe or tap between them.
- Flip between Home and Queue. From other screens, Queue slides up on entry and down on dismissal.
- Keep one persistent transport in the topmost app overlay. Animate between Home and compact controls. Show the seek bar on Home.
- Show the server connection as status text. Edit connections in Settings.
- Group Home transport controls on one surface. Use the same outer margin and row spacing for its neighbors.
- Present Play, Pause, and Resume as actions. Reserve selected styling for modes.
- Put the resource name in each detail toolbar, with the album artist beneath the album title.
- Give long lists a draggable fast scroller. Coalesce page requests during both thumb drags and ordinary scrolling.
- Select Streaming or Remote with a segmented control in the Home toolbar. Keep that choice separate from queue transfer.
- Use compact library rows and give each track number a subtle rounded-square badge.
- Tap anywhere in the Home artwork area to open Queue. Size the square cover to the available space and retain it while browsing. Anchor the connection status above the cover and track metadata below it, each with an 8 dp gap.
- Place compact track metadata beneath the transport buttons with a small gap.
- Use one background beneath the playback header in Queue.
- Use the surrounding surface for settings fields and the theme accent for focus.
- Keep forms and controls compact, with modest corner radii and system-scaled text. Preserve standard touch targets.
- Prefer hardware-accelerated layer transforms for visual motion.
- Follow current Material Design guidance, using Material 3 Expressive components, motion, and standard feedback such as ripple.
- Follow the system theme by default. Let Settings override it with Light or Dark and remember the choice across launches.
- Support portrait, landscape, and Activity recreation from day one. Preserve navigation and screen state across configuration changes.
- Keep musikdroid’s familiar layout, control groupings, and motion directions. Adapt their presentation to Material, available space, and accessibility needs.
- Give work to the owner whose lifetime it needs. Retire legacy runners, mixins, and lifecycle forwarding as their callers migrate.

## Implementation and decisions

Follow the [implementation task list](android-compose-lld.md). Record musikdroid architectural decisions in their own numbered ADR series. [Layered URI navigation](../adr/musikdroid/0001-layered-uri-navigation.md) · [Proposed base and playback controls](../adr/musikdroid/0002-base-and-playback-controls.md) · [Endpoint identity](../adr/musikdroid/0003-scope-library-destinations-to-the-authenticated-endpoint.md)

## Scope

Move musikdroid to one `MainActivity` hosting a Jetpack Compose UI. Jetpack Navigation 3 will own the display of destinations within the app’s layered navigation model. Design the phone, remote-control, and offline experiences around the four layers and URI router. Use the existing UI as the visual and functional reference. Screen boundaries, Intent extras, saved navigation formats, and interaction quirks may all change. Evaluate each flow against the behavior specified here. The dependency upgrade and playback protocol have their own plans. [Android upgrade HLD](android-upgrade-hld.md) · [Android remote playback LLD](android-remote-playback-lld.md)

## Why change the screen model?

The Compose host owns the launcher, search and notification entry points. Browse and detail use the router, and the media service and media-button receiver remain independent of the Activity. [Manifest](../../src/musikdroid/app/src/main/AndroidManifest.xml)

## Material design

Use **Material 3 Expressive**, the current evolution of Material Design 3, as the design baseline for all four layers. Build screens with Compose Material 3 components under one app-level `MaterialTheme`. Use its color roles, typography, shapes, and motion scheme throughout. Ship complete light and dark palettes in the first slice. Follow the system appearance by default and apply changes while the app is open. Use theme roles for system bars, overlays, and transport controls as well as page content. [Material Design 3 in Compose](https://developer.android.com/develop/ui/compose/designsystems/material3)

Choose components for their role in the interaction. Browse and detail pages can share list items, search fields, menus, and top app bars. The playback layer can combine album art with labeled Material buttons and a seek slider. A FAB in the overlay layer represents a primary action. The compact transport groups the track title, artist and album with transport controls on one surface. Use the same accessible labels and touch targets wherever those controls appear. The four-layer model determines what opens and what Back reveals.

Use the interaction feedback built into Material components, including ripple on press where the component supplies it. For custom actions such as tapping album artwork to open playback, use a standard Compose click target with the themed Material indication. Apply feedback once per action and bound it to the tappable surface. Preserve keyboard focus and let sliders provide their own drag feedback. Check press and focus visibility in both light and dark themes during the first browse and playback slice.

## Rotation and configuration changes

Allow portrait and landscape from the first slice. Remove the portrait restriction from the Compose host. A shared layout is sufficient initially: size content to the available window, respect system insets, and make controls reachable when height is limited.

Use Android’s normal configuration-change handling, including Activity recreation. Restore the router’s layers and entry state before handling new navigation input. Keep the selected category, search text, scroll position, and open playback destination through rotation and theme changes. Reattach the UI to the current playback service state. Recreation must neither replay the launch intent nor issue a playback command.

## Four UI layers

| Layer, from bottom to top | What belongs here |
| --- | --- |
| 1. Base | Home and the control for switching to browse categories. Browsing a category such as Albums happens here. Preserve the selected category, filters, and list position when a detail opens above it. |
| 2. Detail | Selecting an item from browse or search opens a detail flow with its own Navigation 3 back stack. Selecting an album opens that album’s tracks as the first entry. Further drill-down pushes entries within the same flow. Popping its last entry reveals the exact list or search results that launched it. |
| 3. Queue | Open Queue over Home, Browse, or an active detail flow. One Back returns to the opener with its history intact. |
| 4. Overlays | Draw controls such as a FAB or a possible floating transport above the active screen. A visible control adds no Back step. If it opens a dismissible menu, Back closes that menu first. A transport action that opens Queue activates layer 3. |

For example, select Albums on the base, scroll to an album, open its tracks, then open the queue. Back from the queue reveals the album’s tracks. Back from the album reveals Albums at its previous position. Opening the same album from search returns to the same query and results. The album screen needs only its album inputs. The underlying layer remembers where the user came from.

Home anchors the base. Back from Browse returns directly to Home, even after visiting several categories. Home offers direct category shortcuts. Browse offers swipeable category tabs.

## Central router and destination URIs

One router owns navigation for the Activity. Every navigation event goes through it, including base switches, drill-down, opening playback, dismissing an overlay with Back, toolbar navigation, system Back, and notification or search entry. Screens can expose small callbacks such as `onAlbumSelected`. Their navigation bindings call the router. Navigation 3 renders the router’s state, and only the router changes the layer selection and stacks.

Each destination has a canonical URI. Proposed examples are `musikcube://app/home`, `musikcube://app/browse/albums`, `musikcube://app/libraries/local/albums/42`, and `musikcube://app/playback/queue`. Feature code uses named builders to construct these URIs from typed inputs. The router matches the URI, validates and decodes its arguments once, and supplies the resolved inputs to the screen. Unknown routes and malformed arguments leave navigation state intact. Library routes carry an endpoint identifier so the same album identifier on two servers can resolve independently. The scheme and paths are provisional internal names. Publishing external deep links is a separate decision.

Opening an album from search and opening it from Albums use the same URI. The router retains the originating base and detail history, so Back takes no destination argument. For predictive Back, the router identifies the entry that would be revealed and commits the change once on completion. A canceled gesture leaves history intact. Pressing play or seeking invokes the playback service directly. Tapping a floating transport to open the queue sends its destination URI to the router.

## Page transitions

Use the platform rendering pipeline for motion. For custom translation, scale, rotation, or opacity, read animated values inside `Modifier.graphicsLayer { … }` so frame updates can change layer properties without recomposing or measuring the page. Use layout animation when surrounding content needs to reflow. Keep standard Material effects on their built-in rendering path. [Compose graphics modifiers](https://developer.android.com/develop/ui/compose/graphics/draw/modifiers)

Every page can define how it enters and exits in both directions. On forward navigation, the outgoing page plays its forward exit while the incoming page plays its forward enter. On Back, the departing page plays its reverse exit while the revealed page plays its reverse enter. Derive the shared transition defaults from the Material motion scheme and allow each page to override any of the four animations.

Apply this contract to Home and browse page switches, pushes and pops within a detail stack, and opening and closing detail or playback over another layer. The host that changes the visible page coordinates both animations. For example, when playback closes over album tracks, playback plays its reverse exit and the existing album page plays its reverse enter at its current scroll position. Keep both participants available until the transition finishes. An overlay control can animate independently. Expanding its menu leaves the underlying page in place.

System Back and an on-screen Back action use the same reverse transition. During a predictive Back gesture, drive the transition from gesture progress. Cancellation restores the original page and stack. Completion performs one navigation step. Respect the system animation-duration setting, including immediate navigation when animations are disabled.

## Navigation and state ownership

| Owner | Responsibility and lifetime |
| --- | --- |
| MainActivity | Host Compose and receive Android intents and platform results. Forward each incoming navigation action to the router once, on cold start or delivery to the existing Activity. |
| Router | Own and restore the base destination, detail stack, playback destination, and dismissible navigation overlays. |
| App composable | Observe router state. Render detail entries with a Navigation 3 `NavDisplay`. Compose the overlays above the active layer. |
| Destination entry | Carry the inputs needed to reopen the screen. Own screen-specific work such as a scoped library request or an unsaved playlist edit. Removing the entry releases that work. |
| Screen composable | Render state and invoke named callbacks such as opening an album or seeking. Keep transient presentation state locally and save browse position and selection with their entry. |
| Playback, connection, and library services | Supply authoritative data and receive commands through explicit feature interfaces. The selected playback service continues handling commands from the UI and system controls after an Activity recreation. |

Use a serializable Navigation 3 `NavKey` carrying the canonical URI. Preserve each visit’s entry state when the same URI occurs more than once. Save the detail stack with its flow so opening playback preserves every entry. Restore destination inputs after process death and query the appropriate library again. If the original server is unavailable or the active library has changed, avoid resolving its identifiers against another server. Keep result sets, service objects, and credentials out of saved navigation state. Use an entry-scoped AndroidX ViewModel where a request or edit must survive recomposition and Activity recreation. [Navigation 3 state ownership](https://developer.android.com/guide/navigation/navigation-3/save-state)

## Tasks, state, and lifecycle

Design each migrated feature around who starts its work, how long the result matters, and who cancels it. Today `RunnerMixin` attaches a task runner to an Activity and forwards pause, resume, save, and detach calls. `ViewModelMixin` restores a custom model by ID and forwards lifecycle events. Retire those mechanisms as their callers migrate. A new abstraction should solve a concrete problem in the Compose app. [RunnerMixin](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/ui/shared/mixin/RunnerMixin.kt) · [ViewModelMixin](../../src/musikdroid/app/src/main/java/io/casey/musikcube/remote/ui/shared/mixin/ViewModelMixin.kt)

- **Screen work.** For a scoped album lookup, an entry-scoped AndroidX ViewModel can launch a coroutine, expose the result as screen state, and cancel the request when the entry is removed. Rotation reattaches the UI to the same model. After process death, use the restored route inputs to load fresh data.
- **Playback.** The service owns playback and queue progression. Screens observe its current state while visible and send commands on user action. A screen leaving composition releases its observation. A progress tick updates the position indicator independently of browse results.
- **Shared UI.** Compose a transport control wherever it belongs and pass it state and actions explicitly. Keep navigation with the router and feature behavior with its owner. This removes the need for a base screen that forwards lifecycle events to a collection of mixins.

Review Rx subscriptions, dependency injection, and service interfaces at each feature boundary. Reuse a piece when it fits the new ownership model. Replace it where it forces screens to manage callbacks, duplicate state, or coordinate another owner's lifecycle. During the first album flow, verify that rotation keeps an in-flight request, popping the entry releases it, and opening playback leaves album state intact.

## System entry and Back

An ordinary launcher resume should reveal the current screen. A playback notification opens Queue over the current detail stack, or over Home on a cold launch. Android system search opens the Browse filter with the submitted text. Deliver each intent once across recreation. Media buttons and notification transport actions operate through the playback service.

Back first dismisses an open menu or dialog, then follows the active layer’s return path. Define download behavior separately when designing that feature: decide what happens to a transfer when the user leaves the screen and how the user explicitly cancels it. The operation owns partial-file cleanup.

## Migration and evidence

| Increment | What proves it works |
| --- | --- |
| Enable Compose, its Kotlin compiler plugin, serialization, and Navigation 3 in the app module. Migrate Home, the Albums browse category, and album detail. Include opening and closing the playback layer in this slice. Build this flow end to end with native Compose destinations. | Open Albums → album tracks → playback and unwind one layer at a time. Verify forward exit and enter, then reverse exit and enter, at each boundary. Cancel a predictive Back gesture over album tracks and confirm the queue remains open. Complete Back and verify the same album and list position on return. Recreate the Activity during playback. Restore a saved browse path after process death. Compare removed host, adapter, and layout code with new route and screen code for this slice. |
| Complete browse, category lists, scoped search, and offline tracks. Move queue, playlist editing, and track download. | Exercise search from within a scoped list, queue changes from another controller, playlist edits across recreation, and download cancellation with partial-file cleanup. |
| Move connections, local and remote settings, diagnostics, and remote EQ. Retire legacy hosts and UI-only mixins as their last callers migrate. | Exercise reconnect and playback-mode switching, launch and notification taps with the app cold and warm, and headset controls with the UI closed. Verify the merged app manifest has one app-owned Activity and exercise the main flows on the supported API 27 floor and current target. |

For the first slice, exercise Albums → album tracks → queue in both light and dark mode. Rotate to landscape with the queue open, change the system theme while the app is visible, then rotate back. Verify that controls remain reachable and legible in both orientations, playback continues, and Back returns to the same album and browse position. Also launch directly in landscape and dark mode to cover initial configuration as well as live changes.

Exercise the router directly with albums opened from browse and search, an invalid URI, and a saved detail stack covered by playback. Verify the destination URIs, the exact return path, and unchanged history on rejection or gesture cancellation.

Before expanding beyond the first slice, review its navigation behavior and measured code size. Use that implementation to settle the smallest useful route vocabulary and state holders. The migration estimate for the remaining screens should reflect that evidence.
