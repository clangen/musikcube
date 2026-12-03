# 0001. Route layered navigation through destination URIs

**Status** — Accepted.

## Context

Browse and search can both open the same album. Opening playback from that album must retain the path back to the originating list. Home is the base anchor.

## Decision

Host Compose in one Activity. Give one router ownership of navigation events and address destinations by canonical URI. Navigation 3 displays the router’s entries. Keep four layers in order: base, detail, playback, and overlays. Browse categories are selections within the base. Back from Browse returns directly to Home regardless of category changes. Back from detail or playback first reveals the underlying entry. Dismissible overlays handle Back before the page beneath them.

## Alternatives and rationale

An Activity per destination distributes history across Android tasks and fragment managers. A single linear history that pushes every selection makes Back replay category changes. Separate layer state lets the router retain the origin of each visit while giving the album one address.

## Consequences

Restore the base selection and detail history independently of playback visibility. Route system and toolbar Back through the same operation. Predictive Back may preview a return path and commits it only on completion.
