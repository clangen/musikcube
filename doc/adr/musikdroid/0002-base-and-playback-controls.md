# 0002. Switch between peer views within a layer

**Status** — Accepted.

## Context

Browse has several ordered categories. Queue can open from Home or from within a detail flow. Both paths need predictable Back behavior.

## Decision

Group the Artists, Albums, Tracks, and Playlists shortcuts with the transport on Home. The Home artwork opens Queue. Browse uses a swipeable pager with adjacent categories preloaded. Back from any category returns to Home. Mount one transport above the navigation display. Home expands it to include seek and playback modes. Other pages share its compact controls. Library and detail pages show track metadata that opens Queue. Reserve the overlay’s measured height so the last list item stays reachable.

Queue is the sole full-screen playback destination. Home and Queue turn around a shared vertical axis, exchanging visibility edge-on. Queue rises over other openers and descends on dismissal. Back always reveals the opener. Streaming and Remote selection stays on Home. Move and Copy remain explicit queue operations.

## Alternatives and rationale

A separate Now Playing face repeated the artwork and metadata already available on Home and added a Back step between Queue and the opener.

## Consequences

The router retains one canonical playback URI and resolves the former Now Playing URI to Queue. The navigation host chooses the motion from the underlying destination. Browse paging still follows the finger.
