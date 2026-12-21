# ADR-0002. Library identity in saved Android destinations

**Status** Reopened for review. The Compose client still uses the server address.

## Context

Album, artist, and playlist IDs are local to a server. Android can restore a detail screen after process death, and the user can change connections while a detail screen is open. Protocol 23 now returns a database UUID at login.

## Decision

Include an endpoint identifier in each library detail URI. Derive it from the authenticated WebSocket scheme, hostname, and port. The browse query owner checks this identifier before creating a detail model. A different authenticated endpoint leaves the detail unavailable. Each connection lifetime owns its results, pending requests, and row commands. Disconnecting cancels requests and invalidates commands synchronously, including when the next connection uses the same endpoint.

## Alternatives and rationale

A bare numeric ID could resolve to unrelated music after reconnecting. Reading the endpoint from saved preferences could identify a new connection before its handshake completes. Using the authenticated endpoint gives the client a usable identity with the current protocol.

## Consequences

Destinations contain no server credentials. Different aliases for a server produce distinct identities. Replacing a database at the same address cannot be detected with this scheme. A durable server-provided library ID would resolve both limitations.
