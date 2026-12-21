# ADR-0011. Extending C records and events safely

**Status** Accepted

**A record can grow only when the caller and the library can still agree
on where every field begins.** A byte count helps when a caller passes a
pointer to one record.

For example, an old app might pass a shorter query to a newer library.
The library can read the size and supply defaults for new fields. Now
consider an array of those records. The old app and the new library would
disagree about where the second record starts.

## Which layouts can change?

| Kind of record | Rule within one major ABI version |
| --- | --- |
| Values passed by copy, views, snapshots, embedded records and instance/table pairs | Keep the layout fixed. A different layout needs a new type and operation. |
| Extensible options and queries passed by pointer, negotiated tables and typed application listeners | Include a byte count and supply a default initializer. Append fields only under the rules below. |

Keep the original alignment, field offsets and required minimum size.
Start the first new field at or beyond the old total size on every platform.
Unused bytes at the end of an old record can contain arbitrary data.

Read only complete fields. Default missing optional fields. Reject an unknown
extension if ignoring it could broaden the request, such as a filter that
limits which sources the caller wants to search.

## How can a callback carry new kinds of events?

An event has a tag that tells the listener which member of a named union
to read. The union shares storage across possible payloads. Keep common
data, such as a playback snapshot, outside it.

Reserve at least eight bytes in each application event union, including
playback, queue and equalizer changes. Listeners ignore unfamiliar tags.
Existing tags always keep their original meaning.

A new payload must fit the union's size and alignment. Larger data can use
a pointer borrowed for the callback if the pointer fits and its lifetime
and extension rules are clear. Otherwise define a new callback.

## Why use both sizes and tags?

Adding sizes everywhere would complicate ordinary values without solving
the array problem. Removing every size would require a new operation for
each optional query field. A size alone cannot tell a listener which
payload to read. A single flag would tie the callback to one interpretation.
