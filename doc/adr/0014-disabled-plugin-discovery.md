# ADR-0014: Skip disabled plugin filenames before loading

Status: accepted

## Context

Opening a native library can run its constructors before the host can validate its descriptor. A plugin with a failing constructor can therefore prevent startup even if the host skips its initializer. Enablement preferences already use the binary's filename.

## Decision

Consult the saved filename preference before opening each candidate. A skipped candidate has a catalog row with its filename and empty descriptor fields. Re-enabling that filename permits identification on the next discovery. A preference change during a session leaves the live capabilities alone.

## Alternatives and consequences

Reading the descriptor on every startup would keep human-readable metadata but execute disabled code. Persisting descriptors would require invalidation rules for replaced binaries and stale IDs. A filename-only row keeps the recovery action independent of both plugin code and a cache. Callers use the filename for display when the name is empty and for changing enablement. A skipped candidate supplies no identity for ID-based settings lookup.

This decision applies to the candidate path the host discovers. A disabled filename can have an enabled alias, and the operating system can load a library as another module's dependency. Session shutdown and worker ownership continue to follow [ADR-0007](0007-c-provider-bootstrap-and-unload-lifetime.md).
