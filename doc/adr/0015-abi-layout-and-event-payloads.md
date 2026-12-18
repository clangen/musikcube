# ADR-0015. Size prefixes and event payloads

Status: accepted

## Context

The ABI version describes the contract a module understands. A function receiving
a pointer may also need to know how many bytes the caller allocated. A size field
cannot change an array's stride, the offset of a following member or the calling
convention for a value passed by copy.

## Decision

Freeze the layout of values, views, snapshots, embedded records and pairs of
instance and table pointers for the ABI major. Introduce a new type and operation
when these need a different layout. Keep a byte count on extensible options and
queries passed by pointer, negotiated tables and all eight typed application
listener records. Supply an initializer for each sized record.

For append-only extensions, preserve alignment and all existing offsets. The first
new field must start at or beyond the old total size on every supported target.
Tail padding can contain arbitrary bytes. Keep checking the original required
prefix, read only complete fields and default absent optional fields. Reject
unknown extensions when ignoring them could broaden the caller's selection,
as with library scope filters.

Use a named union for event-specific data. The tag selects its active member.
Reserve at least eight bytes in each application event union so a small scalar
today can coexist with a different value under a new tag tomorrow. Keep shared
data, such as the plugin playback snapshot, outside the union. Keep the same
record shape for playback, play queue and equalizer changes. Their unions reserve storage
so adding data under a new tag will preserve the callback signature.

## Alternatives and consequences

Tagging every structure makes ordinary values harder to initialize and still
leaves by-value calls and embedded layouts fixed. Removing every size prefix
would require a new operation even for an optional trailing query parameter.
A flat event with a boolean would commit the callback to that one interpretation.
Passing only a change kind or user data would save a small temporary record
but require another registration API to deliver event-specific data later.

Listeners ignore unknown tags and use the original member for each existing tag.
A new member must fit the union's storage and alignment. For larger data, a new
tag can carry a callback-borrowed pointer if it fits, with an explicit lifetime
and its own extension rules. Otherwise introduce a new callback contract.
A byte count alone never identifies which union member is valid.
