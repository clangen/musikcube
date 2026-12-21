# ADR-0001. Layered navigation and destination URIs

**Status** Accepted for the Compose client

**One router owns navigation. Each screen has a stable address, and each
visit remembers how the user got there.** Back returns to the previous
screen with its state intact.

For example, you can open the same item from Browse or Search. Its address
is the same either way. Pressing Back from the item returns you to the
original list and scroll position.

## What does Back do?

The app uses one Activity. Navigation 3 displays the router's entries.
The router checks the visible layers from top to bottom.

| Visible layer | Back action |
| --- | --- |
| Dismissible overlay | Close it before changing the screen underneath |
| Queue | Reveal the exact screen that opened Queue |
| Detail | Return to the previous entry in that visit's history |
| Base | Return from any Browse category directly to Home |

Toolbar Back and system Back use the same operation. Predictive Back can
preview the destination. Only a completed gesture changes the history.

## Why keep separate layers?

Putting every selection on one stack would make Back replay each category
change. An Activity per screen would spread history across Android tasks.
The router can restore the base selection and detail history independently
of whether Queue is visible.

Queue is the only full-screen playback destination. A separate Now Playing
screen duplicated Home and added another Back step. The old Now Playing URI
opens Queue. The shared playback controls add no history entry.

See [controls and motion](../../design/android-compose-hld.md#design-tenets)
and [library identity](0002-library-identity-in-saved-destinations.md).
