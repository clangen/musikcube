# ADR-0008. Source identity and checkpoints during indexing

**Status** Accepted

**Each source has a stable identity and can write only its own records.**
The indexer saves progress in batches. Cancelling a scan rolls back only
the unfinished batch.

For example, if a scan stops halfway through its third batch, the first two
batches remain in the library. The source must be able to resume from there.

## How do we recognize a source?

Combine the plugin ID with a permanent key supplied by the source. Use that
pair to derive a stable numeric ID within the library. Reject two active
sources claiming the same identity.

Display names can change. Standard library hash functions can also change
between builds. Either would make saved records hard to recognize after an
upgrade. Existing built-in IDs need an explicit migration.

## Why limit writes and commit in batches?

An unrestricted SQL connection would let one plugin change another source's
records. A writer tied to one source prevents that, at the cost of adding
a host operation whenever providers need a new kind of write.

One transaction for the entire scan would keep other writers waiting and
discard all progress on failure. Each checkpoint commits the batch and
releases the write lock. A source can read between batches without reserving
the writer.

## What if a source fails to start?

The indexer normally cleans up records whose source no longer exists.
If an enabled source fails to start or cannot identify itself, that cleanup
could delete valid records. Report the failure and stop startup before cleanup.

Skipping the failed source risks data loss. Skipping all cleanup would leave
stale records from unrelated sources. A user who explicitly disables a source
can make its records eligible for removal.

See the [source and writer API](../design/musikcore-c-abi-design.md#indexer-sources-and-source-scoped-writes)
and [plugin shutdown order](0006-c-provider-bootstrap-and-unload-lifetime.md).
