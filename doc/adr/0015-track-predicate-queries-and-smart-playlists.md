# ADR-0015. Shared queries for search and smart playlists

**Status** Accepted for the experimental SDK

**Search, previews and smart playlists use the same query rules.** A smart
playlist saves the rules and evaluates them each time someone opens it.
An open list keeps the results it already has.

For example, you save a rule that selects items rated four stars or higher.
Changing a rating affects the next time you open the list. It leaves the
current queue in its original order.

## How does a preview match the saved list?

A predicate is a test an item must pass, such as the rating rule above.
The query combines those tests with an order and an optional limit.
The library checks the query and runs it.

A normal search uses the sources visible in the current view. The editor
previews the query using the intended [playlist owner](0009-library-scope-query-lifetime.md).
That gives the right count even if the person editing the rules is browsing
a different set of sources. A separate preview evaluator could drift from
the rules used when opening the list.

## What can an editor change?

Manual and smart playlists share IDs, listing, playback and
[result snapshots](0003-origin-bound-results-and-paged-metadata.md). Consumers
must recognize both kinds. Separate listing APIs would preserve the old layout
but force each app to combine two lists.

Change a smart playlist by editing its definition. Reject direct edits to
its rows. Save the name, owner and definition together only if the revision
still matches. Even a rename advances the revision so another editor cannot
silently undo it.

## Why evaluate on open?

Keeping a saved list of matches up to date would require tracking every
change that could affect it, including the passage of time. Evaluating on
open costs a query each time but gives users a clear way to refresh the list.

See the [query and editor design](../design/musikcore-track-predicates-and-smart-playlists.md).
