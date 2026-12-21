# ADR-0009. Source filters and pending queries

**Status** Accepted

**A library view owns its source filters. A query uses the filters in effect
when the app submits it.** Changing those filters cancels pending queries
that depend on them.

For example, two tabs can browse the same database. You limit one tab to
a single source while a search is running. The app should never display
the old search as if it matched the new filter. The other tab stays as it was.

## Which results survive a change?

| When the filter changes | What happens |
| --- | --- |
| The selected sources are still the same | The query continues |
| The dispatcher has yet to accept the result for delivery | The caller receives cancellation, even if the database finishes the work |
| The dispatcher already allowed delivery | The callback can finish with the original result |
| The app already has the result | It keeps its rows, source filters and track references for later reads |

The engine decides between delivery and cancellation while it updates the
filters. It releases the lock before calling the app. The query still gets
[one completion](0002-dispatch-cancellation-and-shutdown.md). Handles for
the same view share filters. Opening a separate view gives it independent
filters.

## Why handle this in the engine?

A global filter would couple unrelated tabs. A filter on each handle would
let two handles for one view disagree. Silently rerunning a query would
change what the caller asked for. Returning a revision with every result
would make each app detect stale replies on its own.

## How do filters affect playlists?

Filters control which playlists appear. Global playlists and those owned by
selected sources are visible. Opening a saved list preserves every entry,
including duplicates, in order. Hiding individual rows would make edits
ambiguous.

Choose the owner explicitly at creation. A playlist owned by one source
accepts only that source's tracks. One invalid edit rejects the whole batch.
Source ownership alone never makes the playlist read-only.

See [filter and playlist rules](../design/musikcore-c-abi-design.md#library-scope-and-source-owned-playlists)
and [smart playlist evaluation](0015-track-predicate-queries-and-smart-playlists.md).
