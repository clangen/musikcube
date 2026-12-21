# Track predicates and smart playlists in musikcore

**Status** — First implementation on the smart playlist feature branches.
[ADR-0015](../adr/0015-track-predicate-queries-and-smart-playlists.md) records the
shared query contract. Automatic refresh of open lists remains separate.

## Recommendation

Build smart playlists on a reusable library query.

- A **predicate** decides whether one track matches.
- A **track predicate query** (`TrackPredicateQuery` in C++) combines a predicate with an order and an optional track limit.
- A **smart playlist** saves a query under a playlist ID, name and owner.

The same evaluator serves advanced search, a rule editor's match count and
playback from a saved playlist.

Make the [rule editor](#building-a-rule-editor) data-driven. Ask the selected
library which tests it accepts. Include [custom tags](#indexed-metadata-in-the-schema)
from the first release so an indexer can add a field without an app update.
Use the same rules in core to validate queries and in each app to populate
controls.

Start with **evaluation on open**. Opening a smart playlist produces a normal
`mc_track_list`. Opening it again can return different tracks. An existing
list keeps its membership and order, so changing a rating cannot make the
next song disappear from an already populated queue.

### Example — Rediscover favorites

Find up to 50 highly rated rock or alternative tracks that have never played
or were last played more than 90 days ago. Put the least recently played first.

```text
ALL
├── Rating >= 4
├── ANY
│   ├── Genre equals "Rock"
│   └── Genre equals "Alternative"
└── ANY
    ├── Last played is missing
    └── Last played is older than 90 days

Order by last played ascending, then track ID
Limit to 50 tracks
```

A track tagged with both genres appears once. A four-star track played exactly
90 days ago does not qualify yet. A never-played track qualifies through the
explicit missing-value rule. If the user plays it today, it drops out on the
next evaluation once its play history has been recorded.

The [iTunes Smart Playlist editor](https://support.apple.com/guide/itunes/create-delete-and-use-smart-playlists-itns3001/windows)
is the interaction reference for nested conditions, limits and live updates.
The first version covers rule editing, ordered results and count limits.
Automatic refresh of an open view is a separate delivery step.

## One model, three uses

| Operation | Which tracks can match? | What survives the request? |
| --- | --- | --- |
| Search | Visible tracks in the submitted library view's source scope | A stable result |
| Query with an owner | Visible tracks allowed by the proposed playlist owner | A stable result whose size supplies the editor count |
| Open a saved playlist | Visible tracks allowed by the stored owner | The definition and a new stable result |

Use the [existing ownership rules](../adr/0009-library-scope-query-lifetime.md).
A global playlist can match every source. A source-owned playlist always
requires its source, including source zero for music files. Apply this restriction
outside the predicate so an `ANY` or `NOT` cannot escape it. A missing source
yields no tracks. It never widens the search to the whole library.

For example, with only Files selected, an ordinary search covers Files. A
query for a global playlist still covers the entire library. Show the
proposed owner in the editor so this difference is visible. Discovery and
predicate queries use the browsing scope when the owner is omitted.
A scope change cancels pending scoped searches under the existing contract.
Queries with an explicit owner and playlist opens by ID remain valid.

The following fixture makes the distinction testable. Use the example rules
at one fixed instant. All tracks are visible except 106.

| ID | Source | Genres | Stars | Last played |
| --- | --- | --- | --- | --- |
| 101 | Files | Rock, Alternative | 4 | Never |
| 102 | Files | Rock | 5 | Exactly 90 days ago |
| 103 | Files | Jazz, Alternative | 5 | 91 days ago |
| 104 | Other | Rock | 4 | 100 days ago |
| 105 | Other | Alternative | 3 | Never |
| 106 | Files | Rock | 5 | Never |

With Files selected, search and a Files-owned query return `[101, 103]`.
The global query and saved playlist return `[101, 104, 103]`. Reducing the global
limit to two returns `[101, 104]`. Repeat the test one second later to check
that 102 now qualifies without a database write.

The current [`mc_library_filter`](../../include/musikcore/library.h) handles
text and categorical selections. It combines alternatives within one field
and intersects different fields. It cannot express the example's nested date
conditions. Keep that API intact. The new search takes a complete predicate query.
It need not change library-wide scope or overload existing search strings.

## Predicate semantics

Each node returns true or false. `ALL` requires every direct child to match,
`ANY` requires at least one, and `NOT` negates one child. A leaf tests one
field. `MATCH_ALL` is an explicit leaf for queries such as the 25 newest
tracks. An empty or malformed expression is an error.

| Fields in the first release | Tests | Operand |
| --- | --- | --- |
| Title, album, artist, album artist, genre | Equals, contains, starts with, is missing | Nonempty UTF-8 text for comparisons |
| Any indexed metadata key, such as `tag:mood` | Same text tests | Nonempty UTF-8 text for comparisons |
| Rating | Equals, less than, at most, greater than, at least | Integer from 0 through 5. Zero means unrated |
| Play count | Same numeric comparisons | Nonnegative integer. Zero means never played |
| Duration | Numeric comparisons, is missing | Whole seconds. Nonpositive stored duration means unknown |
| Date added, last played | Before, on or after, in the last N days, older than N days, is missing | UTC Unix seconds for absolute comparisons, positive integer days for relative ones |

Use the existing `MC_TRACK_FIELD_*` keys for built-ins. Validate each
field/operator pair against this table. The field and operator together
determine the operand type. Reject unknown built-ins, malformed custom keys,
unsupported operators and invalid operands. A future editor can add a typed
year field once the library defines how to interpret incomplete or conflicting
date tags.

- **Text.** Compare literal text, including punctuation, whitespace, percent and
  underscore. For v1, fold ASCII letters case-insensitively and compare other
  UTF-8 characters exactly. Do not depend on the client's locale. This is a
  deliberate limitation for international libraries. Version any later change
  to matching semantics.
- **Multiple tags.** A positive comparison matches any stored value, including
  a secondary artist or genre. `NOT(Genre equals "Rock")` means no genre equals
  Rock. It excludes a track tagged Rock and Jazz. It includes an untagged
  track. Add `NOT(Genre is missing)` to require a tag.
- **Missing values.** Missing text means no nonempty value. A missing timestamp
  has no date. Comparisons against missing fields are false. Negation applies
  to that Boolean result. Normalize missing numeric counts and ratings to zero.
- **Time.** The library owner captures one UTC instant per evaluation, rounded
  down to whole seconds. Convert stored Julian dates to the nearest millisecond
  before rounding down to Unix seconds, avoiding errors at whole-second
  boundaries. A day is 86,400 seconds. For cutoff `T = now − N × 86400`,
  “in the last” means `T <= value <= now` and “older than” means `value < T`.
  Store N, so a relative rule moves with time. Reject arithmetic overflow.
- **Ordering.** Use `mc_track_search_order` and its missing-value policy. Finish
  ties with ascending track ID. For date-added queries compare full
  timestamps before the ID so two additions on the same day sort correctly.
  Apply the track limit after matching, removing
  duplicate track IDs and sorting. A page offset applies to the limited result.
  A limit of zero means all matches, subject to normal backend result limits.

### Indexed metadata in the schema

Build one schema per library view in two steps.

1. Start with a static registry of built-in fields and reusable sets of
   tests for text, ratings, counts, durations and dates.
2. Discover distinct tag names attached to visible tracks in the browsing
   scope for search or the proposed owner's scope for playlist editing.
   Assign each name the shared text type. Return
   these rows through `mc_library_get_track_predicate_query_schema_async` alongside
   the built-ins. No per-tag SDK call or editor code is needed.

[IndexerTrackMetadata.cpp](../../src/musikcore/library/IndexerTrackMetadata.cpp)
stores extra metadata in `meta_keys`, `meta_values` and `track_meta`.
[AllCategoriesQuery.cpp](../../src/musikcore/library/query/AllCategoriesQuery.cpp)
already lists key names library-wide alongside built-ins. For scoped schema
discovery, join the metadata tables to visible tracks and apply the view's
source filter. Fetch names only. Even numeric-looking values are text in v1.

Use `tag:` followed by the exact nonempty UTF-8 key in schema rows, predicate
nodes, saved definitions and remote requests. Strip only the first prefix
when looking up the key. A custom `tag:rating` stays distinct from the
built-in `rating` even if both exist. Persist the name because numeric IDs
can change after a rescan. For example, the editor can save “Mood contains
calm” as `{ "field": "tag:mood", "op": "contains", "text": "calm" }`.

Discovery supplies choices for new rules. The validator accepts any
well-formed custom key with a supported text test, even if the current
view has no values for it. Keep an existing rule editable using the same
text tests. Evaluate it against the playlist owner's tracks. If the key
is absent there, positive comparisons are false and “is missing” is true.
When the key returns, the next evaluation uses its values automatically.
The usual multiple-value and negation rules apply.

Refresh discovery after a committed scan, a scope change or a reconnect.
If the client cannot observe scans, fetch a fresh schema when reopening
the editor. Preserve the draft and rebind controls by key and operator.

## Building a rule editor

The example above should be editable with one reusable row and a group
that can contain rows or other groups. Here is one possible layout.

```text
Rediscover favorites                              In [All sources ▾]

Match [all ▾] of the following                 [+ Rule]  [+ Group]
  [Rating      ▾] [is at least  ▾] [★★★★☆]
  Match [any ▾] of the following               [+ Rule]  [+ Group]
    [Genre       ▾] [is           ▾] [Rock          ]
    [Genre       ▾] [is           ▾] [Alternative   ]
  Match [any ▾] of the following               [+ Rule]  [+ Group]
    [Last played ▾] [is missing   ▾]
    [Last played ▾] [is older than▾] [90] days

Order by [Least recently played ▾]       [✓] Limit to [50] tracks
```

Call `mc_library_get_track_predicate_query_schema_async` when opening the
editor. The returned `mc_track_predicate_query_schema` describes the values that
`mc_track_predicate_query` accepts for search or a saved playlist. It contains
one row per field and one per **(field type, operator)** pair and the available
sort orders. A null owner selects the browsing
scope. Supply the same owner as the query when editing, and refresh the schema
when that owner changes. Always include the custom tag type's tests even
when there are no visible keys. An absent saved key uses that type.

Use the field rows to fill the first menu. Selecting a field narrows the
operator menu. Selecting an operator determines the input. None of these
edits requires a round trip.

| Field | Operator | Operand kind | Example control |
| --- | --- | --- | --- |
| Genre | Equals | Text | Editable text with optional suggestions |
| Rating | At least | Rating | Stars with an explicit unrated value (0 through 5) |
| Play count | Less than | Integer | Nonnegative number |
| Duration | Greater than | Seconds | Minutes and seconds |
| Last played | Before | UTC seconds | Local date and time picker |
| Last played | Older than | Days | Positive number followed by “days” |
| Last played | Is missing | None | Hide the value control |

The library owns the valid combinations, units and bounds. Apps own
localized labels, layout and input controls. Use stable field keys and enum
values for identity. Keep a single registry in core for discovery and
validation. A new field using familiar operators and operand kinds should
work without adding a new row implementation. Fall back to the field key
when a localized label is unavailable.

The existing `mc_library_list_category_fields_async` lists browsable names.
Those names alone cannot describe a test. For text fields that are also
browsable, use `mc_library_filter_categories_by_name_async` for optional
suggestions when the browsing scope matches the proposed owner. For a custom
tag, pass the raw name only if the category API resolves it to that tag.
Otherwise allow free text without suggestions. Store the text and allow
values absent from the library.

### Editing a draft

1. **Load.** Copy the schema into the editor. For a saved playlist, read its
   definition and revision, then rebuild the tree in child order. Bind each
   leaf by field and operator. Preserve the exact timestamp, order and limit
   on an unchanged round trip. If a saved rule or order is unsupported, keep
   the original intact and disable saving with an explanation.
2. **Edit.** Give each draft row a stable UI identity so moving or inserting
   siblings preserves focus. Groups offer all or any. Negate a group or an
   individual test by wrapping it in a single-child `NOT`. Allow
   unfinished rows while editing. When an operator changes, clear incompatible
   values. Switching from “before” to “older than” must never reuse a Unix
   timestamp as a day count. Clear both operand slots for “is missing”.
3. **Count matches.** Validate inline rows against the schema. Removing
   the final top-level rule explicitly clears filtering. Empty nested groups
   remain invalid. Clear the count on every edit and disable saving for
   incomplete drafts. Debounce valid changes, flatten the tree and call
   `mc_library_open_track_predicate_query_async` with the same owner as schema
   discovery. Read `mc_track_list_get_count` on the result after limiting
   and release it without fetching metadata. Cancel superseded requests
   and discard late results by draft generation.
4. **Save.** Submit the same query with the chosen owner on create or
   the original revision on update. Core validates again. Keep the draft on
   failure. Counting matches never writes a playlist.

## Public C API

Represent the tree in preorder. A group declares the number of **immediate**
children. Each child's subtree follows in full before its next sibling. This
keeps the input contiguous for C and language bindings. There are no recursive
allocations, node pointers or child indices to keep alive. Editors can maintain
ordinary nested objects and flatten them once on submission.

### Listing and opening playlists

Reuse the existing listing API. Append `mc_playlist_kind kind` to
[`mc_playlist_entry`](../../include/musikcore/library.h) and copy it into
the C++ `PlaylistEntry`. Declare the enum before the entry in the header.
Kind is independent of ownership. Both manual and smart playlists can be
global or belong to a source.

| What the caller needs | Operation | Result |
| --- | --- | --- |
| Populate a playlist picker | Existing `mc_library_list_playlists_async` | ID, name, owner and kind for each playlist in one request |
| Browse or play a saved playlist | Existing `mc_library_open_playlist_async` | Tracks for either kind |
| Edit a smart playlist | New `mc_library_read_smart_playlist_definition_async` | Entry, rules, order, limit and revision |

Keep the generic `MC_LIBRARY_CATEGORY_PLAYLISTS` browser on its existing
category row format. A picker that needs to distinguish smart playlists can
use the typed list directly, without fetching a definition for each row.

### Data and entry points

Include `<musikcore/library.h>` for the [public C types and declarations](../../include/musikcore/library.h).
The [header-only C++ wrappers](../../include/musikcore/library.hpp) own the
[predicate tree and discovery data](../../include/musikcore/library/query.hpp)
across asynchronous calls. The SDK adds five exports.

| Operation | Purpose |
| --- | --- |
| `mc_library_get_track_predicate_query_schema_async` | Discover field names, reusable tests and sort orders for a view or explicit owner |
| `mc_library_open_track_predicate_query_async` | Query the active source filter (`NULL`) or an explicit global or source owner |
| `mc_library_create_smart_playlist_async` | Create a playlist and save its definition at revision 1 |
| `mc_library_read_smart_playlist_definition_async` | Read the owner, name, query and revision for editing |
| `mc_library_update_smart_playlist_async` | Save name, ownership and definition together if the revision still matches |

`mc_track_predicate_query_schema` holds field and test arrays. Match
`mc_predicate_field.type` to `mc_predicate_test.type`, then use the test's
operand kind and bounds. If a saved custom key has disappeared from the
field array, use `custom_tag_type`. Each `mc_predicate_node` carries an
operator and either its immediate child count or a field key and typed value.

### Calling the API

This is the entire query from the example. The same `query` can be
passed to open or create. The editor can release these arrays and
strings as soon as the submission call returns.

```c
#include <musikcore/library.h>

mc_result open_favorites(
    mc_context* context, const mc_library* library,
    mc_track_search_completion_fn done, void* data, mc_request_id* request)
{
    const mc_predicate_node rules[] = {
        { MC_PRED_ALL, 3, NULL, NULL, 0 },
            { MC_PRED_GE, 0, MC_TRACK_FIELD_RATING, NULL, 4 },
            { MC_PRED_ANY, 2, NULL, NULL, 0 },
                { MC_PRED_EQ, 0, MC_TRACK_FIELD_GENRE, "Rock", 0 },
                { MC_PRED_EQ, 0, MC_TRACK_FIELD_GENRE, "Alternative", 0 },
            { MC_PRED_ANY, 2, NULL, NULL, 0 },
                { MC_PRED_IS_MISSING, 0, MC_TRACK_FIELD_LAST_PLAYED, NULL, 0 },
                { MC_PRED_OLDER_THAN_DAYS, 0, MC_TRACK_FIELD_LAST_PLAYED, NULL, 90 }
    };

    mc_track_predicate_query query = MC_TRACK_PREDICATE_QUERY_DEFAULT;
    query.predicate.nodes = rules;
    query.predicate.node_count = sizeof(rules) / sizeof(rules[0]);
    query.order = MC_TRACK_SEARCH_LAST_PLAYED_ASC;
    query.max_tracks = 50;

    const mc_playlist_owner owner = { MC_PLAYLIST_GLOBAL, 0 };
    return mc_library_open_track_predicate_query_async(
        context, library, &owner, &query, done, data, request);
}
```

The header-only C++ wrapper should own rule strings and children by value.
A small set of constructors such as `AllOf`, `AnyOf`, `Not`, `AtLeast` and
`OlderThanDays` can prevent field and operand mismatches. Build the C views
from those values at submission. Copy readback into the same owning model
during the callback. Provide an owning C++ schema with field enumeration,
per-field tests and lookup by field and operator. All evaluation stays in musikcore.

### Validation, ownership and compatibility

- Validate exactly one complete tree. Start with one pending root, consume one
  slot per record and push a group's child count. Pop completed groups. Reject
  extra roots, unfinished groups, empty `ALL` or `ANY`, `NOT` with other than
  one child, and leaves with children. The default empty initializer is for
  construction only. It cannot accidentally match the entire library.
- Every v1 schema supports `ALL`, `ANY`, `NOT` and `MATCH_ALL` as part of
  the fixed grammar. Only field tests appear in `tests`. An explicit track
  limit ranges from 1 through `INT32_MAX`. Zero disables the limit.
- Core enforces fixed resource limits internally. The schema describes editor
  choices and numeric operand ranges. The current implementation accepts up to
  256 nodes, depth 16 including the root, 8 KiB per text operand and 256 KiB of
  field keys and text combined, excluding terminators. Bound counts before
  allocating or adding lengths. Apply the same semantic limits at C submission,
  database decode and server ingress. Allow 2 MiB for the stored JSON definition
  to accommodate escaped text. Bound serialized requests independently before
  parsing. Use the existing request and result budgets as additional limits.
- Schema discovery, predicate evaluation and definition reads accept a
  `NULL` library to follow the context selection. Changing the selection
  cancels these reads, even with an explicit playlist owner. Writes require
  an explicit library.
- Require a valid library, a supported order, valid ownership and a nonnegative
  source ID. Require zero in the unused global source field. Reject invalid
  inputs with `MC_ERROR_INVALID_ARGUMENT` and exceeded limits with
  `MC_ERROR_REQUEST_TOO_LARGE`. Reject unknown query extensions that could
  narrow the result with `MC_ERROR_UNSUPPORTED`. Never discard a condition.
- Use a new search entry point. Appending a predicate to the current search
  struct would let a runtime that reads only the old prefix silently return
  tracks the caller intended to exclude. Keep predicate values independent of
  library handles so the same expression can be used with different libraries.
- Follow the [async dispatch contract](musikcore-c-abi-design.md#async-requests-and-dispatch).
  Copy the nodes and referenced strings before returning. Immediate rejection
  produces no callback. Accepted requests get one nonzero request ID and one
  terminal completion on the context dispatcher. The caller keeps `user_data`
  alive through completion. Use existing cancellation, shutdown and write
  outcome rules.
- A successful predicate query transfers a track list to the callback. Release
  it with `mc_track_list_destroy`. Playlist entries, definitions, nested
  pointers and errors are borrowed for the callback only. On failure, return
  null result pointers and zero counts, revision or ID. A successful smart
  playlist write returns its positive library-scoped playlist ID.
- **Change the entry layout before ABI freeze.** The list callback receives
  a contiguous array. Adding `kind` changes the size of each entry, so an old
  binary would misread the second row. Rebuild core, bindings and callers
  together. After freeze, [ADR-0011](../adr/0011-abi-layout-and-event-payloads.md)
  fixes array element layouts and the embedded predicate pair for the ABI
  major. Pass the sized query by pointer.

## Saving, editing and playing

1. **Create.** Add a `smart_playlists` table keyed by `playlists.id`, with a
   positive definition revision and a versioned definition document. Create
   the parent and definition in one transaction at revision 1. The parent
   keeps its name and nullable source ownership. No definition row means a
   manual playlist. No computed membership is written to `playlist_tracks`.
2. **Edit.** Read the definition and revision by ID. Count draft matches
   without saving. Apply with the revision read by the editor. Compare and
   increment the revision in the same transaction as the update. A stale
   edit returns `MC_ERROR_STALE_SNAPSHOT` so the editor can reload and offer
   to reapply changes. Revisions cover name, ownership, rules, order and limit.
   Pass the same name and ownership options as on creation. A separate
   rename also advances the revision so another editor cannot overwrite it.
   When the source changes, refresh the schema and count for the new owner
   while keeping all draft values.
3. **Open.** Reuse `mc_library_open_playlist_async`. Read the owner, definition
   and matching tracks from one database snapshot. An empty result is valid.
   Preserve list origin and album boundaries. A computed row has no saved
   occurrence ID, so `mc_track_list_get_playlist_track_id` returns zero.
   Use `entry.kind` and write capabilities to decide whether to offer row
   edits.
4. **Protect membership.** Reject manual replace, append, move and remove on
   a smart target with `MC_ERROR_UNSUPPORTED`, including writes through
   plugins and remote clients. Check inside the write transaction. Editing rules
   on a manual playlist is likewise unsupported. A missing target returns
   `MC_ERROR_NOT_FOUND` for definition operations. Keep manual ordering and
   duplicates unchanged. Use `mc_library_save_playlist_from_tracks_async` with
   ID zero to save a fixed, independently editable copy.
5. **Delete and notify.** Delete the definition with its parent atomically.
   Publish existing create, rename, contents-changed and delete notifications
   after a successful commit where supported. A definition edit publishes
   contents-changed even when the resulting tracks happen to be identical.

### Storage and execution

Schema 16 in [LocalLibraryService.cpp](../../src/musikcore/library/LocalLibraryService.cpp)
adds the definition table and a trigger to remove definitions when their
parents are deleted. Existing playlists need no data rewrite. A read-only
open must never migrate a database. Standalone read-only handles keep their
existing unsupported playlist contract. Require a managed backend for the
new operations.

Use one internal versioned document for persistence and remote requests.
A nested form is convenient for diagnostics. Preserve child order when
converting to and from the public preorder array. Use stable names for
operators and sort orders. Never persist native struct bytes or pointers.

```json
{
  "version": 1,
  "where": {
    "all": [
      { "field": "rating", "op": "ge", "number": 4 },
      { "any": [
        { "field": "genre", "op": "eq", "text": "Rock" },
        { "field": "genre", "op": "eq", "text": "Alternative" }
      ] },
      { "any": [
        { "field": "last_played", "op": "is_missing" },
        { "field": "last_played", "op": "older_than_days", "number": 90 }
      ] }
    ]
  },
  "order": "last_played_asc",
  "max_tracks": 50
}
```

Store the document as UTF-8 text. A future version the reader cannot
interpret returns unsupported. A malformed stored document returns
`MC_ERROR_IO`. Neither case falls back to an empty manual playlist or to all
tracks. Retain the definition so a compatible client can recover it.

Share the visible-track query, ordering and result construction in
[TrackReadQueries.cpp](../../src/musikcore/library/query/TrackReadQueries.cpp).
Compile validated nodes to parenthesized expressions using an allowlist of
columns, joins and operators. For custom tags bind the raw key to `meta_keys.name`
and compare against `meta_values.content` through `track_meta`. Never
interpolate a key into SQL. Bind every value. Escape pattern characters
for literal substring and prefix operations. Use correlated `EXISTS` tests
for multi-valued fields and make scalar tests return false for missing values
before applying `NOT`. This prevents duplicate rows and SQLite's null logic
from changing the rules.

Branch by playlist kind in [GetPlaylistQuery.cpp](../../src/musikcore/library/query/GetPlaylistQuery.cpp).
[Category browsing](../../src/musikcore/library/query/CategoryTrackListQuery.cpp)
already delegates playlist reads there. Apply the saved limit before caller
pagination so page two cannot extend a top-50 result past rank 50.
Forward the requested range and typed failures through category opens.
For ungrouped results return one false album flag per ID on every path.
Keep the manual ordering unchanged. Enforce write restrictions in the shared
playlist queries, including the plugin entry-removal path. Checking only the
SDK or the editor would leave other writers able to bypass the restriction.

## Remote libraries and live updates

### Remote contract

Predicate queries and smart playlists are part of the 4.0 remote library
contract. Managed libraries expose both SDK capabilities. The login exchange
requires no separate feature flag. Writes still require the write capability.

Early 4.0 builds can authenticate without implementing `ListPlaylistsQuery`.
Upgrade the server core and its server plugin together before deploying
clients that expect playlist kinds. Rebuild clients and language bindings
against the matching SDK because `mc_playlist_entry` changed size.

Track predicates include schema discovery. The server discovers custom
keys in the remote view. Accept remote tag names even if they have never
appeared in the client's local database. Intersect advertised tests and
orders with those the client core can encode and validate. Narrow numeric
ranges to values both sides accept. Omit incompatible tests from
new drafts. Refuse an unsupported saved definition as a whole. A missing
tag name alone does not make a definition unsupported.

The existing playlist listing API uses [ListPlaylistsQuery](../../src/musikcore/library/query/ListPlaylistsQuery.h).
Each row carries an ID, name, optional source and a required `mc_playlist_kind`.
Reject a missing or unknown kind. Category results remain generic. A rejected
write leaves the database unchanged and produces no events.
When copying or appending a playlist category, distinguish an unreadable
definition from a successful evaluation with zero matches. Only the latter
can produce an empty copy.

The library owner evaluates the rules, including the clock and tag comparison
semantics. Compile the same validated definition for a local library and a
remote server. Register typed commands in the [query registry](../../src/musikcore/library/QueryRegistry.cpp).
Carry them through the existing [plugin library service](../../src/musikcore/api-impl/plugin/PluginLibraryService.cpp)
and [WebSocket library handlers](../../src/plugins/server/WebSocketServerLibrary.cpp).
Validate on the server even when the client validated first. Keep SQL private.
Reject duplicate object keys in queries, saved definitions, playlist
listings, track lists and row edit replies. Track and occurrence IDs must
be positive integers. A predicate preview has no saved occurrences.

Preserve typed failures on the wire so clients can distinguish a rejected
write from a lost reply. A fractional, out-of-range or repeated status in
a smart playlist write or row edit leaves the outcome unknown. At the same
instant, local and remote evaluation of the same data must return the same
ordered track IDs.

Follow [remote reconnection rules](../adr/0014-remote-library-reconnection.md).
Cancel superseded queries. After reconnect, reopen the displayed playlist. Never replay a write automatically. If the
outcome is unknown, re-read the listing or definition before offering a
retry. If duplicate names or a scoped listing prevent confirming a create,
warn that retrying may create a duplicate. A different database UUID
invalidates the prior editor's target.

### Automatic refresh is a second contract

[Playlist subscriptions](../adr/0012-library-status-and-observers.md) cover
committed creates, renames, edits and deletes. A server advertising
`playlist_events` sends a `library_changed` broadcast with `type` set to
`playlist`, `change` set to the `mc_playlist_event_type` value and a positive
`playlist_id`. Refresh the listing and reopen an affected result on a contents
change, including a rule edit. Keep the running play queue intact.

Live views would also need a **possible membership change** after committed
scans, metadata edits, ratings and play history updates.
[Rating writes](../../src/musikcore/library/query/SetTrackRatingQuery.cpp)
and [play-history writes](../../src/musikcore/library/query/MarkTrackPlayedQuery.cpp)
can change membership without a playlist mutation.

Start with one invalidation per affected library per dispatch batch. Refresh
only visible smart playlists. Coalesce changes while a refresh is in flight
and discard superseded results. A rolling date rule can change with no writes,
so also refresh visible time-dependent lists at a documented cadence, initially
once a minute and on resume. Preserve selection and scroll position by track
ID where possible. Keep automatic remote refresh behind a separate capability
until the server can notify the client. Never re-evaluate every saved rule on
each play or rewrite a running queue.

## Delivery and acceptance

| Step | Deliverable | Evidence required before moving on |
| --- | --- | --- |
| 1. Local predicates | Schema discovery, owner-aware queries, validator, query compiler, C and header-only C++ APIs | Verify each advertised test against the validator, including bounds. Run the example on an isolated library. Test invalid trees, secondary tags, missing data, cutoff boundaries, stable ties, source isolation, literal wildcards, cancellation and input lifetime. |
| 2. Saved playlists | Migration, kind in playlist entries, revisioned reads and edits, common open path, manual write guards | Reopen a pre-migration library. List mixed kinds in one callback and verify every row in C and C++. Keep ordinary duplicates and ordering. Test concurrent editors, failed transactions, read-only access, every mutation path, result paging and an unchanged playing queue. |
| 3. Remote parity | Typed requests and errors, server evaluation | Run the same fixtures locally and remotely. Cover a server with fewer tests or orders, invalid playlist kinds, reconnects, library replacement and an interrupted write. |
| 4. First editor and live views | Inline group editor, match count, edit rules, save as regular playlist, visible-view refresh | Exercise query cancellation while typing, selection retention, no feedback loop on refresh and time-only expiry with a controlled clock. |

For each SDK step, document ownership and units, update the [ABI checklist](musikcore-c-abi-lld.md),
export inventory and ABI baselines, and test installed C and C++ consumers.
Keep the existing experimental ABI version. Benchmark a broad text search, a
multi-genre query and a date-sorted top 50 against ordinary search on the
same large library. Record query plans, latency, memory and remote bytes before
adding indexes or caching membership.

**First milestone.** Build the example through a small editor model using
only the public schema and grammar. Add a field with a known operand kind
to the test registry and verify it appears without changing editor code.
Switch Last played between absolute time, relative days and missing. Check
that stale values disappear and that a late count cannot replace a newer
result. Round-trip the nested tree, order and limit, then query with a
controlled clock and both global and source-owned fixtures.

**Indexed metadata fixture.** Resolve source and external ID before clearing
old metadata links in the index transaction. Use a fresh source-plugin record
for each scan of the same ID. Index a track with both `calm` and `bright`
under `mood`. Verify that discovery offers one field, either value matches
the track once and negating “equals calm” excludes it. Save the rule, remove
the last occurrence of the key, rescan and reopen the editor. Verify that
the rule survives, “is missing” matches and reindexing under a new key ID
restores the match. Repeat remotely with no local `mood` tag. Cover a key
such as `play_count` that collides with a built-in and a key present only
outside the active scope. Repeat with zero visible custom keys.

Future indexers could declare numeric, date or Boolean types for custom
tags. Preserve the text semantics of existing saved definitions.

Defer playlist references and cycle handling, checked-only
membership, random sampling, manual ordering of computed rows, duration or
byte budgets, and a frozen playlist that retains editable rules. The fixed-copy
operation gives users a way to keep today's results immediately.
