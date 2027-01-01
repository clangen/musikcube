# musikcore for Rust

This crate provides safe Rust access to musikcore's public C API. It has no UI
framework or async runtime dependency. `musikcore::ffi` remains available when
an operation needs direct C interoperability.

## Start a runtime

All engine services are enabled by default. A service selection is fixed when
its context is created, and musikcore adds required dependencies automatically.
For example, playback enables library and plugin services, but not indexing.

Use the context with `Services::PLUGINS` for plugin management, equalizer,
live output, visualizer and spectrum operations. Other contexts return
`ErrorKind::Unsupported`. Their event streams omit equalizer notifications.
Rebuild against the matching native SDK.

```rust,no_run
use musikcore::{Context, Services};

let mut musikcore = Context::builder()
    .plugin_directory(musikcore::default_plugin_directory())
    .services(Services::PLAYBACK | Services::INDEXER)
    .build()?;

musikcore.dispatch()?;
musikcore.close()?;
# Ok::<(), musikcore::Error>(())
```

Metadata budgets are also fixed at creation. Use
`.query_limits(QueryLimits { max_rows: 4096, max_fields: 96, ..Default::default() })`
to permit larger pages or wider projections. Defaults are 100 rows per page,
1000 maximum rows, and 64 keys; zero selects the native default for a field.

`Services::LIBRARY` starts with the default local library selected. Connect a
remote library explicitly using `RemoteSession`. With `Services::NONE`, you can
still open libraries and submit requests. `Services::PLUGINS` is enough for a
standalone URI `Player`.

## Local libraries

Open each additional library on the context that will use it. Use
`LibraryAccess::ReadOnly` to inspect a database, `ReadWriteExisting` to edit
an existing database, or `ReadWrite` to allow creation. The context owns
each writer until shutdown. Views of one writer have independent filters.

```rust,no_run
use musikcore::{Context, Library, LibraryAccess, Scan};
use std::path::Path;

let context = Context::builder().build()?;
let original = context.default_local_library()?;
let archive = Library::open_local(&context, Path::new("archive"), LibraryAccess::ReadWriteExisting)?;
context.set_library(Some(&archive))?;
let mut indexer = archive.indexer(&context)?;
context.set_library(Some(&original))?;

let request = indexer.schedule_with_completion(Scan::All, |result| {
    if let Err(error) = result {
        eprintln!("{error}");
    }
})?;
context.wait(&request)?;
# Ok::<(), musikcore::Error>(())
```

An indexer follows its library through selection changes. Adding, removing
or replacing directories queues a scan when the path set changes. Use
`take_events()` to monitor all activity on the library and
`schedule_with_completion()` for the outcome of a specific scan.

## Submit work and receive results

Async methods return `Result<Request>`. Rejected submissions return an error
immediately and never invoke the callback. Accepted callbacks run exactly once
during dispatch, a blocking wait, or shutdown. They receive an owned
`Result<T>` rather than native pointers or callback-scoped diagnostics.

```rust,no_run
use musikcore::{Context, Search, TrackRange, track_fields};
use std::{cell::RefCell, rc::Rc};

let mut musikcore = Context::builder()
    .plugin_directory(musikcore::default_plugin_directory())
    .build()?;
let library = musikcore.library()?;
let completed = Rc::new(RefCell::new(None));
let output = completed.clone();

let request = library.query(
    &musikcore,
    musikcore::LibraryFilter { track_filter: "Bj?rk", ..Default::default() },
    TrackRange { fields: &[track_fields::TITLE, track_fields::ARTIST], ..Default::default() },
    move |result| *output.borrow_mut() = Some(result),
)?;

musikcore.wait(&request)?;

let page = completed.borrow_mut().take().unwrap()?;
for row in page.rows() {
    if let Some(title) = row.get_named(track_fields::TITLE)? {
        println!("{title}");
    }
}
musikcore.close()?;
# Ok::<(), musikcore::Error>(())
```

Use an SDK that exports `mc_context_wait_and_dispatch` and `mc_request_wait`.
`wait(&request)` drives the owning context until the callback returns. The
callback receives the operation result, including cancellation. Other callbacks
can run while waiting. To block for one pass, use `wait_and_dispatch()?` and
check your exit condition again. UI hosts can keep calling `dispatch()?`
from their event loop.

The default wake hook unparks the thread that calls build, even if the builder
was configured on another thread. UI hosts can supply
`Wake::Callback` to signal their event loop. The hook may run on native workers:
it should only wake the owner, without dispatching or destroying the runtime.

Dropping a `Request` leaves work scheduled. Call `cancel()` explicitly when its
result is no longer needed. Cancellation still produces a terminal callback.
`InFlight` means a mutation has reached its backend; `OutcomeUnknown` means a
remote write may have applied, so reread before retrying it.

## Ownership and threads

- `Context` and native handle owners are move-only and stay on their creating
  thread. They do not implement `Clone`, `Copy`, `Send`, or `Sync`.
- `TrackList` preserves membership, order, and duplicates. Reading it fetches
  current metadata, including missing values for removed tracks.
- `TrackPage` owns its strings independently of its context. `TrackRow` and
  returned `&str` values cannot outlive the page. Missing text is `None`;
  explicitly empty text is `Some("")`. Multivalue metadata remains available.
- Callback-scoped lists and artwork are copied into owned Rust values. Page
  strings and queue IDs can be read without copying.
- A remote session has its own lifetime. Keep the browsing view across
  reconnects to the same database. Its filters survive. A database change
  permanently disconnects the old view. Playlist IDs, track IDs, track lists
  and references remain usable on the same database. Interrupted writes
  are never replayed automatically.
- `ContextEvents` and `Indexer` can be stored beside their context without
  self-references. Dropping them unsubscribes while that context is running.
  Context shutdown unsubscribes before delivering terminal request callbacks,
  so those callbacks can safely release views. Later indexer calls return `Closed`.
  Retired views never act on a replacement runtime.
- Playback handles may outlive context shutdown. Their operations then return
  `NotFound`; retained result pages remain readable.
- Rust callback panics are caught before returning into C and resume after the
  native dispatch/shutdown call returns. Implicit context destruction propagates
  a queued panic after releasing the runtime, unless already unwinding.
- Explicit `close` reports teardown errors. An unexpected native refusal during
  `Drop` aborts instead of freeing callback storage still used by native code.

Use `Duration` for playback seeks and `Volume::new(fraction)?` for normalized
volume from 0.0 through 1.0.

Use `TrackField::custom` for library-specific metadata. A named read returns an
error if the field was omitted from the projection, and `None` if a projected
field has no value. `values_named` reads every value for a projected field.

Use `RelatedCategoriesQuery::new(track_fields::ARTIST)` with `Library::get_related_categories`
to request a bounded page of artist values. Set `filter.track_filter` and
`filter.selections` to narrow the tracks that supply the values. The owned
`CategoryPage` includes the returned entries, the total count, and an
optional anchor position. Use `CategoryNameQuery` and `Library::filter_categories_by_name`
for name filtering independent of track membership. Dispatch the context to deliver the callback.
Each page observes the library when that request runs, so refresh loaded
pages when the library or search changes.

Playlist reads and writes use `PlaylistId`, and playlist entries use `TrackId`.
These IDs and `SourceId` keep their originating library alive. You can use
them with another view when `library.same_library(&other)` returns true.
Views sharing a writer or a remote connection match, even when their filters
differ. Independent read-only opens have separate identities.
If restoring a stored raw ID, establish
which library it belongs to before using the library's explicit conversion
method. Use `create_playlist` to name a new list and `replace_playlist_tracks`
to replace the contents of an existing list while retaining its name.

Use `library.status()?.uuid` to recognize a database across restarts. A lazy
read-only view has no UUID. Use `same_library` for live IDs, since two open
connections to the same database still have independent lifetimes.

Changing the selected view keeps playback running. A local queue can mix
libraries. Use `queue.len()` for size and `queue.tracks()?.copy_rows(&[2, 1])`
to preserve each row’s library. Mixed queues expose no bulk IDs. Playlists
and remote commands still require one compatible library. Keep the remote
session alive while streaming from a server.

Use `library.status()?.capabilities.contains(LibraryCapabilities::PLAYLIST_EVENTS)`
to check for playlist notifications. Keep the result of
`library.playlist_events(&context)?` with the tab and call `take_events()`
after dispatch. It continues to receive edits while another tab is selected.
Drop the subscription and outstanding IDs when closing the library.

`Context::read_setting` and `Context::write_setting` accept application-defined
`SettingKey<T>` values. Each key determines its value
type and store. Use `Settings::read_custom` or `write_custom` for custom
keys. Writes update memory until the store is saved.

Pass `OutputDeviceSelection::SystemDefault` or
`OutputDeviceSelection::Device(id)` to `Output::select_device` along with the
driver from the configuration snapshot. The call requests a playback reload
after selection succeeds. `OutputConfiguration::selected_device` is `None`
when the driver follows the system default.

## Smart playlists

Use `Playlist.kind` to distinguish manual and smart playlists. Both open via
`Library::playlist`. Only manual playlists accept membership edits. Build a
`predicates::TrackPredicateQuery` using the fields, tests, units and sort orders
returned by `Library::track_predicate_query_schema`. Pass the same
`PredicateScope` for discovery and evaluation. `Browsing` follows the library
filter, `Global` includes every source and `Source(&id)` selects one owner.

```rust,no_run
use musikcore::{Context, Library, Sort, predicates::*};
fn count(context: &Context, library: &Library) -> musikcore::Result<()> {
    let query = TrackPredicateQuery {
        predicate: Predicate::Test {
            field: "rating".into(),
            comparison: Comparison::AtLeast,
            value: Value::Number(4),
        },
        order: Sort::DateAddedDescending,
        max_tracks: Some(25),
    };
    let request = library.open_track_predicate_query(
        context, PredicateScope::Global, &query, |result| {
            if let Ok(tracks) = result { println!("{} matches", tracks.len()); }
        },
    )?;
    context.wait(&request)
}
```

Save a `SmartPlaylist` with `create_smart_playlist`. For edits, read
`smart_playlist_definition`, modify its `playlist` field and pass the definition
to `update_smart_playlist`. A stale revision requires a fresh read. Check the
library before retrying a write with an unknown outcome. Use
`create_playlist_from_tracks` to freeze a snapshot as a new manual playlist.
The staged SDK and runtime must agree on the enlarged native playlist entry.

## Available surfaces

The safe layer covers contexts and service selection; requests and cancellation;
local and remote libraries; searches, categories, albums, artwork and
playlists; track references and metadata pages; library playback and queue edits;
URI players; indexing; settings; output; equalizer; plugin configuration;
server configuration; runtime paths; locale lookup; spectrum/native visualizer
controls; logging; and lyrics/Last.fm requests.

`EventSource<T>` and `Subscription<T>` also expose the synchronous C event
mechanism with typed events and automatic cleanup. They are separate from the
context dispatcher. The C delivery-scope functions are implementation hooks for
cross-language subscriptions; Rust callers use publish rather than pairing them
manually.

The egui player uses the safe layer throughout, including library operations,
settings, playback, and observers. It has no direct musikcore FFI calls. UI filters, viewport
caches, credentials, and artwork textures stay in the player.

## Build, docs, and checks

Run `node script/build-and-stage-sdk.js` from the repository root to stage the
native SDK under `build/sdk`. Set `MUSIKCORE_SDK` to use another installation.
Install Rust and libclang for bindgen, and add the SDK's `bin` directory to
`PATH` on Windows. On macOS, [egui's build script](../../src/musikcube/egui/build.rs)
uses `DEP_MUSIKCORE_RUNTIME_DIR` to set the development runtime search path.

For local egui builds, `node script/build-egui.js` uses the checkout's headers
and sets `MUSIKCORE_RUNTIME_DIR` and `MUSIKCORE_LINK_DIR` to the native build
outputs. Direct Cargo builds default to the installed SDK.

Run the following checks from the repository root.

```sh
cargo fmt --all -- --check
cargo clippy --locked --workspace --all-targets --all-features -- -D warnings
cargo test --locked -p musikcore
cargo doc --locked --no-deps -p musikcore --open
node tests/scripts/egui/check.js
```

Maintained public APIs require Rustdoc comments. `rustfmt.toml` defines formatting
for both bindings and the player.

Tests cover native rejection cleanup, exactly-once completions, cancellation,
shutdown, callback/wakeup panics, thread and page lifetimes, copied diagnostics,
Unicode/missing/empty/multivalue metadata, ordered duplicates, real plugins,
WAV indexing and silent playback, queue revisions, settings validation, and
an authenticated loopback remote. Service-backed tests launch a child with a
private profile under `build/`; they never use the user's collection. The small
metadata fixtures use the `sqlite3` command. No external server or network
service is required; live lyrics/Last.fm provider responses are not tested.

The native binding suite has been run against the staged macOS and Windows x64
SDKs. See the [Windows setup](../../doc/build-windows.md) for
linking and runtime paths.
