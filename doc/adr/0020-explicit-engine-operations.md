# ADR 0020. Explicit context for live engine operations

## Status

Accepted for the experimental application and plugin ABIs.

## Context

A request-only context could change an equalizer owned by another context.
It could even register a listener, but only the engine's dispatcher received
the change. With one context per tab, the caller had no way to tell which
context would handle an operation.

## Decision

Pass the owning context to application calls that use live plugins, the
equalizer, audio output or visualizers. Require `MC_SERVICE_PLUGINS` before
dispatching work or registering an equalizer listener. Return
`MC_ERROR_UNSUPPORTED` when that service is absent. Deliver events on the
same context. A handle that already identifies its owner needs no second
context argument.

Playback remote plugins use seven callbacks on `mc_plugin_playback_service`
to read and adjust the equalizer, inspect and select output, and request a
reload. The host supplies its context internally. Saved playback preferences
(transport, preamp and ReplayGain), settings stores and logging configuration
remain process-wide.

## Alternatives

An implicit engine makes the same call act on another context depending on
what the process has started. Passing the application context to a plugin
would also give it access to unrelated services. Creating another engine
would control different state and conflict with the single configured engine.

## Consequences

Applications can open independent library tabs and explicitly target the
engine when they need local audio controls. The plugin service table limits
what the host exposes through that table. Native plugins still run in the
host process. The changed C signatures and table layout require rebuilding
applications, bindings and plugins together.
