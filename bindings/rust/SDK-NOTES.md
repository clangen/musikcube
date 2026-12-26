# SDK observations from the Rust frontend

## Addressed

- **Connection and async error context.** Version rejection returns
  `MC_ERROR_UNSUPPORTED` and `MC_REMOTE_INCOMPATIBLE_VERSION`, with a message
  naming the server and required major/minor version. Patch differences remain
  compatible. Completion details survive session release and are not replaced by
  a later socket-close reason. Other async failures name their action and
  available reason; the frontend displays that message without a duplicate label.

- **Explicit remote lifecycle.** `mc_remote_session_register_listener` observes a
  session even while the local library is selected. Notifications wake the host
  and run on context dispatch. Unregistering, destroying the session, or
  closing the context cancels pending notifications.
- **Local-only startup.** `MC_CONTEXT_START_LOCAL` now defers the managed default
  remote connection until selection or explicit reconnect, preserving saved
  settings. No client suppression of the default endpoint is required.
- **Reusable scan cancellation.** `mc_indexer_cancel` stops an active scan
  cooperatively, discards already queued scans, and permits later scheduling.
  `MC_INDEXER_CANCELLED` is distinct from successful completion. Processed changes
  remain, and incomplete scans skip missing-track cleanup. Music folders exposes
  Stop scan while indexing. Provider lifecycle calls may delay cancellation;
  an in-progress filesystem/tag-reader call is not forcibly interrupted.

- **Output reload during startup.** The frontend's integration tests exposed
  a pending stream reporting Stopped while buffering. A delayed output reload
  destroyed it without restarting. The core fix preserves private startup
  intent, including Prepare/Wait, and samples startup state in a safe order.
  Deterministic native regressions cover stable and transitioning startup and
  explicit Stop. Cancelled scans also invalidate cached queue metadata, including
  after library switches. The plugin SDK ABI is unchanged.
- **Category queries on existing servers.** The core adapts category requests
  to the capabilities of the connected server. Clients use the same paged
  category API for local and remote libraries; each page includes the total.
  Remote compatibility queries can require additional requests and may read
  the full category result before returning a page.
- **Playback from an explicit remote library.** The demo passes its remote
  library to `mc_context_set_library`. Changing the browsing selection leaves
  the local playback queue on its original library. The queue survives a
  reconnect to the same database. A different database retires the old
  handles and clears that queue.

## Rust binding decisions

The [Rust API guide](README.md) describes ownership, callbacks, error handling,
and the current safe surface. The C++ headers informed native contracts, while
Rust uses Drop, Result, enums with associated values, and page-scoped references.
Generated declarations remain in ffi; application caches and presentation stay
in the example.

Sized C structs and default service selection are initialized by the binding.
Accepted closures are reclaimed exactly once, including on shutdown; rejected
submissions release them immediately. Callback-scoped data becomes owned Rust
values, while page metadata and queue IDs retain zero-copy access. User callback
and wakeup panics are contained until native code returns.

The example uses the safe surface throughout. No musikcore C handles, callback
trampolines, setting unions, or manual result destruction remain in the UI.
Event and indexer handles keep weak runtime identities, allowing callers to store
them beside their Context without self-references. Shutdown retires native
registrations before their Rust storage can be released; retired handles cannot
unsubscribe a replacement runtime. A reusable track-window cache may be worth
extracting only when a second real caller needs the same behavior.

Native SDK discovery remains explicit via MUSIKCORE_SDK, with runtime directory
metadata available to downstream build scripts. Linux/Windows runtime packaging
and live online-provider validation remain separate from current macOS checks.
