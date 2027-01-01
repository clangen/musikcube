mod support;

/* these tests use private library directories and SQLite fixtures. they
exercise the installed C ABI without starting plugins or reading user settings. */
use musikcore::{
    Context, ErrorKind, Library, LibraryAccess, RemoteSession, RemoteSessionOptions, RemoteState,
    Search, Services, TrackField, TrackRange, track_fields,
};
use std::{
    cell::{Cell, RefCell},
    io::Write,
    path::PathBuf,
    process::{Command, Stdio},
    rc::Rc,
    sync::{
        Mutex, MutexGuard,
        atomic::{AtomicU64, Ordering},
    },
    time::{Duration, Instant},
};
static RUNTIME: Mutex<()> = Mutex::new(());
static NEXT: AtomicU64 = AtomicU64::new(0);

/* serialize cases that modify process-wide test state. */
fn runtime() -> MutexGuard<'static, ()> {
    RUNTIME.lock().unwrap_or_else(|e| e.into_inner())
}
/* each case has a database under the ignored build root and removes it on exit. */
struct Fixture(PathBuf);
impl Fixture {
    /* seed edge metadata directly so tag normalization cannot erase missing,
    empty, Unicode, or multivalue cases before the reader sees them. */
    fn new() -> Self {
        let root = PathBuf::from(env!("CARGO_MANIFEST_DIR"))
            .join("../../build/binding-tests")
            .join(format!("{}-{}", std::process::id(), NEXT.fetch_add(1, Ordering::Relaxed)));
        std::fs::create_dir_all(&root).unwrap();
        let sql = "CREATE TABLE tracks(id INTEGER PRIMARY KEY,title TEXT,visible INTEGER,duration INTEGER,visual_artist_id INTEGER,album_id INTEGER,visual_genre_id INTEGER,disc INTEGER,track INTEGER);
            INSERT INTO tracks VALUES(1,'音楽 — Björk 🎵',1,2,1,1,1,1,1),(2,'Second',1,3,1,1,1,1,2),(3,'Hidden',0,4,1,1,1,1,3);
            CREATE TABLE replay_gain(track_id INTEGER PRIMARY KEY,track_gain REAL,track_peak REAL,album_gain REAL,album_peak REAL);
            CREATE TABLE artists(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO artists VALUES(1,'Artist');
            CREATE TABLE albums(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO albums VALUES(1,'Album');
            CREATE TABLE genres(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO genres VALUES(1,'Genre');
            CREATE TABLE meta_keys(id INTEGER PRIMARY KEY,name TEXT); INSERT INTO meta_keys VALUES(1,'empty'),(2,'multi');
            CREATE TABLE meta_values(id INTEGER PRIMARY KEY,meta_key_id INTEGER,sort_order INTEGER,content TEXT);
            INSERT INTO meta_values VALUES(1,1,0,''),(2,2,0,'First'),(3,2,1,'Second');
            CREATE TABLE track_meta(track_id INTEGER,meta_value_id INTEGER); INSERT INTO track_meta VALUES(1,1),(1,2),(1,3);";
        /* pass UTF-8 on stdin. older Windows shells can transcode argv through
        their ANSI code page, corrupting the bytes this fixture must test. */
        let mut sqlite = Command::new("sqlite3")
            .arg("-batch")
            .arg(root.join("musik.db"))
            .stdin(Stdio::piped())
            .stdout(Stdio::piped())
            .stderr(Stdio::piped())
            .spawn()
            .expect("sqlite3 is needed to create the test database");
        sqlite.stdin.take().unwrap().write_all(sql.as_bytes()).unwrap();
        let output = sqlite.wait_with_output().unwrap();
        assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
        Self(root)
    }
    /* open an independent library identity without starting runtime services. */
    fn library(&self, context: &Context) -> Library {
        Library::open_local(context, &self.0, LibraryAccess::ReadOnly).unwrap()
    }
}
impl Drop for Fixture {
    /* release only this test's database after native owners have gone away. */
    fn drop(&mut self) {
        std::fs::remove_dir_all(&self.0).unwrap();
    }
}
/* bounded dispatch waits diagnose a missing completion instead of hanging. */
fn until(context: &Context, ready: impl Fn() -> bool) {
    let deadline = Instant::now() + Duration::from_secs(10);
    while !ready() {
        context.dispatch().unwrap();
        assert!(Instant::now() < deadline, "completion timed out");
        if !ready() {
            std::thread::park_timeout(Duration::from_millis(2));
        }
    }
}
/* detect leaked closure captures on rejection, cancellation, or completion. */
struct DropProbe(Rc<Cell<usize>>);
impl Drop for DropProbe {
    /* count capture releases to distinguish completion from leaked userdata. */
    fn drop(&mut self) {
        self.0.set(self.0.get() + 1);
    }
}

#[test]
fn owned_context_defaults_selection_errors_and_idempotent_close() {
    /* a service-free context must not silently start the engine or select a
    library. explicit closure is observable and dropping it again is safe. */
    let _lock = runtime();
    let mut context = Context::builder().services(Services::NONE).build().unwrap();
    assert_eq!(context.services().unwrap(), Services::NONE);
    assert_eq!(context.library().err().unwrap().kind, ErrorKind::NotFound);
    assert_eq!(context.default_local_library().err().unwrap().kind, ErrorKind::Unsupported);
    assert_eq!(musikcore::Player::new(&context).err().unwrap().kind, ErrorKind::Unsupported);
    context.close().unwrap();
    assert_eq!(context.dispatch().unwrap_err().kind, ErrorKind::Closed);
    assert_eq!(context.wait_and_dispatch().unwrap_err().kind, ErrorKind::Closed);
    assert_eq!(context.library().err().unwrap().kind, ErrorKind::Closed);
    context.close().unwrap();
}

#[test]
fn pages_preserve_unicode_empty_missing_multivalue_and_outlive_context() {
    /* page ownership, rather than callback or context lifetime, keeps every
    metadata byte alive. explicit empty values must not collapse into missing. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let library = fixture.library(&context);
    let page = Rc::new(RefCell::new(None));
    let out = page.clone();
    let request = library
        .query(
            &context,
            musikcore::LibraryFilter::default(),
            TrackRange {
                fields: &[
                    track_fields::TITLE,
                    TrackField::custom("empty").unwrap(),
                    TrackField::custom("missing").unwrap(),
                    TrackField::custom("multi").unwrap(),
                ],
                ..Default::default()
            },
            move |result| *out.borrow_mut() = Some(result.unwrap()),
        )
        .unwrap();
    until(&context, || request.is_finished());
    drop(library);
    drop(context);
    let page = page.borrow_mut().take().unwrap();
    assert_eq!(page.len(), 2);
    assert_eq!(page.total(), 2);
    assert_eq!(page.field_count(), 4);
    assert_eq!(page.field_name(3).unwrap(), Some("multi"));
    assert_eq!(page.field_name(999).unwrap(), None);
    let row = page.row(0).unwrap();
    assert_eq!(row.id(), 1);
    assert_eq!(row.get(0).unwrap(), Some("音楽 — Björk 🎵"));
    assert_eq!(row.get(1).unwrap(), Some(""));
    assert_eq!(row.get(2).unwrap(), None);
    assert_eq!(row.get_named(TrackField::custom("empty").unwrap()).unwrap(), Some(""));
    assert_eq!(row.get_named(TrackField::custom("missing").unwrap()).unwrap(), None);
    assert_eq!(row.get_named(track_fields::ARTIST).unwrap_err().kind, ErrorKind::InvalidArgument);
    assert_eq!(
        row.values_named(TrackField::custom("multi").unwrap())
            .unwrap()
            .collect::<Result<Vec<_>, _>>()
            .unwrap(),
        vec!["First", "Second"]
    );
    assert_eq!(row.value_count(3), 2);
    assert_eq!(row.value(3, 0).unwrap(), Some("First"));
    assert_eq!(row.value(3, 1).unwrap(), Some("Second"));
    assert_eq!(row.value(3, 2).unwrap(), None);
    assert!(page.row(2).is_none());
    assert_eq!(request.cancel().unwrap_err().kind, ErrorKind::Closed);
}

#[test]
fn ordered_results_keep_duplicates_and_retain_origin_after_parent_drop() {
    /* IDs remain scoped to the original library and result handles are not
    consumed by read submissions or dependent track identities. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let tracks = fixture.library(&context).make_tracks(&[2, 1, 2, 999]).unwrap();
    assert_eq!(tracks.ids().collect::<Vec<_>>(), [2, 1, 2, 999]);
    assert_eq!(tracks.id(4), None);
    let selected = tracks.copy_rows(&[1, 2, 1]).unwrap();
    assert!(tracks.copy_rows(&[]).is_err());
    assert!(tracks.copy_rows(&[1, 4]).is_err());
    let track = tracks.track(1).unwrap();
    assert_eq!(track.id(), 1);
    let page = Rc::new(RefCell::new(None));
    let out = page.clone();
    let request = tracks
        .read(
            &context,
            TrackRange {
                fields: &[track_fields::TITLE],
                ..Default::default()
            },
            move |result| *out.borrow_mut() = Some(result.unwrap()),
        )
        .unwrap();
    drop(tracks);
    assert_eq!(selected.ids().collect::<Vec<_>>(), [1, 2, 1]);
    assert_eq!(selected.track_id(0), Some(track.track_id().unwrap()));
    until(&context, || request.is_finished());
    let page = page.borrow_mut().take().unwrap();
    assert_eq!(page.rows().map(|r| r.id()).collect::<Vec<_>>(), [2, 1, 2, 999]);
    assert_eq!(page.row(3).unwrap().get(0).unwrap(), None);
    assert_eq!(track.library().unwrap().make_tracks(&[1]).unwrap().len(), 1);
}

#[test]
fn rejected_submission_releases_capture_without_invoking_callback() {
    /* a closed dispatcher rejects synchronously and never owns the closure;
    this path used to require careful manual Box cleanup in each client. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let mut context = Context::builder().services(Services::NONE).build().unwrap();
    let library = fixture.library(&context);
    context.close().unwrap();
    let drops = Rc::new(Cell::new(0));
    let probe = DropProbe(drops.clone());
    let result = library.search(&context, Search::default(), move |_| {
        drop(probe);
        panic!("rejected callback ran");
    });
    assert_eq!(result.err().unwrap().kind, ErrorKind::Closed);
    assert_eq!(drops.get(), 1);
}

#[test]
fn shutdown_delivers_once_and_releases_capture_even_without_dispatch() {
    /* accepted work must finish during teardown even when the host never
    drives its event loop, and a dropped Request must not discard callbacks. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let count = Rc::new(Cell::new(0));
    let out = count.clone();
    let drops = Rc::new(Cell::new(0));
    let probe = DropProbe(drops.clone());
    drop(
        fixture
            .library(&context)
            .search(&context, Search::default(), move |_| {
                out.set(out.get() + 1);
                drop(probe);
            })
            .unwrap(),
    );
    drop(context);
    assert_eq!(count.get(), 1);
    assert_eq!(drops.get(), 1);
}

#[test]
fn cancellation_and_callback_panic_leave_dispatcher_usable() {
    /* cancel before dispatch selects a terminal cancellation. a Rust panic
    must unwind after returning from C, without poisoning subsequent dispatch. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let code = Rc::new(Cell::new(None));
    let out = code.clone();
    let request = fixture
        .library(&context)
        .search(&context, Search::default(), move |result| {
            out.set(Some(result.err().map(|e| e.kind)))
        })
        .unwrap();
    request.cancel().unwrap();
    context.wait(&request).unwrap();
    context.wait(&request).unwrap();
    assert_eq!(code.get(), Some(Some(ErrorKind::Cancelled)));
    let request = fixture
        .library(&context)
        .search(&context, Search::default(), |_| panic!("user completion panic"))
        .unwrap();
    let deadline = Instant::now() + Duration::from_secs(10);
    let mut caught = false;
    while !caught {
        caught =
            std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| context.dispatch().unwrap()))
                .is_err();
        assert!(Instant::now() < deadline);
        std::thread::park_timeout(Duration::from_millis(2));
    }
    assert!(request.is_finished());
    context.dispatch().unwrap();
}

#[test]
fn remote_observer_replacement_removal_and_owned_session_lifetime() {
    /* no network connection is needed to exercise initial-state delivery and
    observer retirement. queued callbacks must not access replaced closures. */
    let _lock = runtime();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let remote = RemoteSession::new(RemoteSessionOptions {
        host: "127.0.0.1",
        ..Default::default()
    })
    .unwrap();
    assert_eq!(remote.state(), RemoteState::Disconnected);
    let drops = Rc::new(Cell::new(0));
    let probe = DropProbe(drops.clone());
    let first = remote
        .register_listener(&context, move |_| {
            let _keep = &probe;
            panic!("replaced observer ran");
        })
        .unwrap();
    let states = Rc::new(RefCell::new(Vec::new()));
    let out = states.clone();
    let second =
        remote.register_listener(&context, move |state| out.borrow_mut().push(state)).unwrap();
    drop(first);
    assert_eq!(drops.get(), 1);
    context.dispatch().unwrap();
    assert_eq!(*states.borrow(), [RemoteState::Disconnected]);
    drop(second);
    context.dispatch().unwrap();
    assert_eq!(states.borrow().len(), 1);
    drop(context);
    drop(remote);
}

#[test]
fn embedded_nul_is_rejected_before_native_submission() {
    /* Rust strings guarantee UTF-8, but permit NUL. reject it before handing
    input to C so malformed requests cannot truncate text or leak captures. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let error = fixture
        .library(&context)
        .search(
            &context,
            Search {
                filter: musikcore::LibraryFilter {
                    track_filter: "bad\0query",
                    ..Default::default()
                },
                ..Default::default()
            },
            |_| panic!("invalid text callback"),
        )
        .err()
        .unwrap();
    assert_eq!(error.kind, ErrorKind::InvalidArgument);
    assert_eq!(error.native_code, None);
}

#[test]
fn writable_views_share_edits_in_their_own_context() {
    let _lock = runtime();
    let fixture = Fixture::new();
    let first = fixture.0.join("música");
    let second = fixture.0.join("second");
    let a = Context::builder().services(Services::NONE).build().unwrap();
    let b = Context::builder().services(Services::NONE).build().unwrap();
    let missing = Library::open_local(&a, &first, LibraryAccess::ReadWriteExisting);
    assert_eq!(missing.err().unwrap().kind, ErrorKind::NotFound);
    assert!(!first.exists());
    let left = Library::open_local(&a, &first, LibraryAccess::ReadWrite).unwrap();
    let right = Library::open_local(&a, &second, LibraryAccess::ReadWrite).unwrap();
    let view = Library::open_local(&a, &first, LibraryAccess::ReadWriteExisting).unwrap();
    assert_eq!(left.indexer(&a).err().unwrap().kind, ErrorKind::Unsupported);
    assert_eq!(left.indexer(&b).err().unwrap().kind, ErrorKind::InvalidArgument);
    assert_eq!(b.set_library(Some(&left)).unwrap_err().kind, ErrorKind::InvalidArgument);
    let busy = Library::open_local(&b, &first, LibraryAccess::ReadWriteExisting);
    assert_eq!(busy.err().unwrap().kind, ErrorKind::Busy);
    a.set_library(Some(&right)).unwrap();
    let changes = view.playlist_events(&a).unwrap();
    let uuid = left.status().unwrap().uuid.unwrap();
    assert_eq!(uuid.len(), 36);
    assert_eq!(uuid, view.status().unwrap().uuid.unwrap());
    assert_ne!(uuid, right.status().unwrap().uuid.unwrap());
    assert!(left.same_library(&view));
    assert!(!left.same_library(&right));
    assert!(left.status().unwrap().capabilities.contains(
        musikcore::LibraryCapabilities::WRITE | musikcore::LibraryCapabilities::PLAYLIST_EVENTS
    ));
    assert_eq!(left.track_id_from_raw(1).unwrap(), view.track_id_from_raw(1).unwrap());
    assert_ne!(left.track_id_from_raw(1).unwrap(), right.track_id_from_raw(1).unwrap());
    let save = left
        .create_playlist(&a, "Shared", &[], |saved| {
            assert!(saved.unwrap().is_some());
        })
        .unwrap();
    a.wait(&save).unwrap();
    let delivered = changes.take_events();
    assert_eq!(delivered.len(), 1);
    assert_eq!(delivered[0].0, musikcore::PlaylistEvent::Created);
    let id = delivered[0].1.as_ref().unwrap();
    assert_eq!(id, &left.playlist_id_from_raw(id.as_raw()).unwrap());
    let shared = view
        .playlists(&a, |rows| {
            assert_eq!(rows.unwrap()[0].name, "Shared");
        })
        .unwrap();
    let independent = right.playlists(&a, |rows| assert!(rows.unwrap().is_empty())).unwrap();
    a.wait(&shared).unwrap();
    a.wait(&independent).unwrap();

    drop(a);
    let reopened = Library::open_local(&b, &first, LibraryAccess::ReadWriteExisting).unwrap();
    assert_eq!(reopened.status().unwrap().uuid.unwrap(), uuid);
    assert!(!reopened.same_library(&left));
}

#[test]
fn creation_error_owns_diagnostic_and_preserves_first_context() {
    let _lock = runtime();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let error = Context::builder().services(Services::NONE).logging(true).build().err().unwrap();
    assert_eq!(error.kind, ErrorKind::Unsupported);
    assert!(!error.message.is_empty());
    context.dispatch().unwrap();
    drop(context);
    assert!(!error.to_string().is_empty());
}

#[test]
fn worker_wakeup_panics_return_to_rust_without_crossing_c() {
    /* a host-loop hook can run on a native worker. contain its panic there and
    let the owner observe it at an explicit dispatch boundary. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder()
        .services(Services::NONE)
        .wake(musikcore::Wake::Callback(Box::new(|| panic!("wakeup panic"))))
        .build()
        .unwrap();
    let request = fixture.library(&context).search(&context, Search::default(), |_| {}).unwrap();
    let deadline = Instant::now() + Duration::from_secs(10);
    let mut caught = false;
    while !caught {
        caught =
            std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| context.dispatch().unwrap()))
                .is_err();
        assert!(Instant::now() < deadline, "wakeup panic was not forwarded");
        if !caught {
            std::thread::park_timeout(Duration::from_millis(2));
        }
    }
    /* normal Drop still settles the outstanding request after a host panic. */
    let _ = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| drop(context)));
    assert!(request.is_finished());
}

#[test]
fn native_rejection_reclaims_pending_closure() {
    /* invalid ratings are rejected by C before accepting a request. this
    exercises the native rejection cleanup, independently of Rust validation. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let track = fixture.library(&context).make_tracks(&[1]).unwrap().track(0).unwrap();
    let drops = Rc::new(Cell::new(0));
    let probe = DropProbe(drops.clone());
    let rejected = track.set_rating(&context, 6, move |_| {
        drop(probe);
        panic!("rejected callback ran");
    });
    assert_eq!(rejected.err().unwrap().kind, ErrorKind::InvalidArgument);
    assert_eq!(drops.get(), 1);
    context.dispatch().unwrap();
    assert_eq!(drops.get(), 1);
}

#[test]
fn teardown_panic_releases_runtime_before_unwinding() {
    /* completion panic during implicit shutdown must be observable in Rust,
    while the context has already stopped all native references to userdata. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let request = fixture
        .library(&context)
        .search(&context, Search::default(), |_| panic!("teardown completion panic"))
        .unwrap();
    let caught = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| drop(context)));
    assert!(caught.is_err());
    assert!(request.is_finished());
    let replacement = Context::builder().services(Services::NONE).build().unwrap();
    replacement.dispatch().unwrap();
}

#[test]
fn retired_event_view_does_not_unsubscribe_a_replacement_context() {
    /* views may outlive a closed context. their Drop must never use a stale
    native pointer or clear a new runtime's subscription at a reused address. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let mut first = Context::builder().services(Services::NONE).build().unwrap();
    let retired = first.events().unwrap();
    first.close().unwrap();
    let replacement = Context::builder().services(Services::NONE).build().unwrap();
    let active = replacement.events().unwrap();
    drop(retired);
    replacement.set_library(Some(&fixture.library(&replacement))).unwrap();
    replacement.dispatch().unwrap();
    assert!(active.take_events().iter().any(|event| matches!(
        event,
        musikcore::ContextEvent::LibraryChanged {
            selection_changed: true
        }
    )));
    drop(replacement);
    drop(active);
}

#[test]
fn builtin_keys_map_to_c_values_without_terminating_nul() {
    /* normal Rust string keys must not leak C's trailing NUL into requests. */
    assert_eq!(musikcore::track_fields::TITLE.as_str(), "title");
    assert_eq!(musikcore::runtime_abi_version(), musikcore::ABI_VERSION);
}

#[test]
fn async_failure_keeps_operation_and_copies_diagnostic_before_callback_returns() {
    /* the shared native trampoline must not replace an operation-specific
    error with a generic label, or retain a callback-scoped error pointer. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let empty = fixture.0.join("empty");
    std::fs::create_dir(&empty).unwrap();
    let context = Context::builder().services(Services::NONE).build().unwrap();
    let library = Library::open_local(&context, &empty, LibraryAccess::ReadOnly).unwrap();
    let error = Rc::new(RefCell::new(None));
    let out = error.clone();
    let request = library
        .search(&context, Search::default(), move |result| *out.borrow_mut() = result.err())
        .unwrap();
    until(&context, || request.is_finished());
    drop(library);
    drop(context);
    let error = error.borrow_mut().take().expect("missing database must fail");
    assert_eq!(error.operation, "search tracks");
    assert!(!error.message.is_empty());
    assert!(error.native_code.is_some());
}

#[test]
fn shutdown_completion_can_drop_event_views() {
    /* isolate the historical abort: a callback owning the subscription must
    release it safely during explicit shutdown, close, and implicit Drop. */
    const CHILD: &str = "MUSIKCORE_SHUTDOWN_VIEW_CHILD";
    if std::env::var_os(CHILD).is_none() {
        let result = support::child_output(
            Command::new(std::env::current_exe().unwrap())
                .args(["--exact", "shutdown_completion_can_drop_event_views", "--nocapture"])
                .env(CHILD, "1"),
        );
        assert!(
            result.status.success(),
            "{}\n{}",
            String::from_utf8_lossy(&result.stdout),
            String::from_utf8_lossy(&result.stderr)
        );
        return;
    }
    let _lock = runtime();
    let fixture = Fixture::new();
    for teardown in 0..3 {
        let mut context = Context::builder().services(Services::NONE).build().unwrap();
        let events = context.events().unwrap();
        let request = fixture
            .library(&context)
            .search(&context, Search::default(), move |_| drop(events))
            .unwrap();
        match teardown {
            0 => context.shutdown().unwrap(),
            1 => context.close().unwrap(),
            _ => drop(context),
        }
        assert!(request.is_finished());
    }
}

#[test]
fn moved_builder_wakes_the_thread_that_builds_the_context() {
    /* configure on one thread and build on another. the native observer's
    initial wake must leave a park token for the owner, not the builder thread. */
    let _lock = runtime();
    let builder = Context::builder().services(Services::NONE);
    let elapsed = std::thread::spawn(move || {
        let context = builder.build().unwrap();
        let remote = RemoteSession::new(RemoteSessionOptions {
            host: "127.0.0.1",
            ..Default::default()
        })
        .unwrap();
        let _listener = remote.register_listener(&context, |_| {}).unwrap();
        let start = Instant::now();
        std::thread::park_timeout(Duration::from_millis(300));
        start.elapsed()
    })
    .join()
    .unwrap();
    assert!(
        elapsed < Duration::from_millis(150),
        "owner did not receive its wake token: {elapsed:?}"
    );
}

#[test]
fn query_limits_control_page_defaults_and_projection_budgets() {
    /* applications can increase native budgets through safe Rust, rather
    than dropping to raw context creation for large pages or wide metadata. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Context::builder()
        .services(Services::NONE)
        .query_limits(musikcore::QueryLimits {
            default_rows: 1,
            max_rows: 2048,
            max_fields: 65,
        })
        .build()
        .unwrap();
    let library = fixture.library(&context);
    let page = Rc::new(RefCell::new(None));
    let out = page.clone();
    let request = library
        .query(&context, musikcore::LibraryFilter::default(), TrackRange::default(), move |value| {
            *out.borrow_mut() = Some(value.unwrap())
        })
        .unwrap();
    until(&context, || request.is_finished());
    let first = page.borrow_mut().take().unwrap();
    assert_eq!(first.len(), 1);
    assert_eq!(first.total(), 2);
    let keys = vec![track_fields::TITLE; 65];
    let out = page.clone();
    let request = library
        .query(
            &context,
            musikcore::LibraryFilter::default(),
            TrackRange {
                limit: 2048,
                fields: &keys,
                ..Default::default()
            },
            move |value| *out.borrow_mut() = Some(value.unwrap()),
        )
        .unwrap();
    until(&context, || request.is_finished());
    let page = page.borrow_mut().take().unwrap();
    assert_eq!(page.len(), 2);
    assert_eq!(page.field_count(), 65);
    assert!(
        library
            .query(
                &context,
                musikcore::LibraryFilter::default(),
                TrackRange {
                    limit: 2049,
                    ..Default::default()
                },
                |_| panic!("over-budget query accepted")
            )
            .is_err()
    );
    drop(context);
    let error = Context::builder()
        .services(Services::NONE)
        .query_limits(musikcore::QueryLimits {
            max_rows: usize::MAX,
            ..Default::default()
        })
        .build()
        .err()
        .unwrap();
    assert_eq!(error.kind, ErrorKind::InvalidArgument);
}

#[test]
fn reentrant_dispatch_preserves_live_service_subscriptions() {
    /* rejecting a nested owner-thread dispatch must leave observer storage
    and registrations intact for the next accepted event-loop turn. */
    let _lock = runtime();
    let fixture = Fixture::new();
    let context = Rc::new(Context::builder().services(Services::NONE).build().unwrap());
    let events = context.events().unwrap();
    let nested = context.clone();
    let request = fixture
        .library(&context)
        .search(&context, Search::default(), move |_| {
            assert_eq!(nested.dispatch().unwrap_err().kind, ErrorKind::Busy);
            assert_eq!(nested.wait_and_dispatch().unwrap_err().kind, ErrorKind::Busy);
        })
        .unwrap();
    until(&context, || request.is_finished());
    context.set_library(Some(&fixture.library(&context))).unwrap();
    context.dispatch().unwrap();
    assert!(
        events
            .take_events()
            .iter()
            .any(|event| matches!(event, musikcore::ContextEvent::LibraryChanged { .. }))
    );
}

#[test]
fn waits_deliver_once_and_reject_an_old_contexts_request() {
    let _lock = runtime();
    let fixture = Fixture::new();
    let mut context = Context::builder().services(Services::NONE).build().unwrap();
    let calls = Rc::new(Cell::new(0));
    let seen = calls.clone();
    let request = fixture
        .library(&context)
        .search(&context, Search::default(), move |result| {
            result.unwrap();
            seen.set(seen.get() + 1);
        })
        .unwrap();
    while !request.is_finished() {
        context.wait_and_dispatch().unwrap();
    }
    context.wait(&request).unwrap();
    assert_eq!(calls.get(), 1);
    context.close().unwrap();
    assert_eq!(context.wait(&request).unwrap_err().kind, ErrorKind::Closed);

    // A request remains tied to its original context after shutdown.
    let other = Context::builder().services(Services::NONE).build().unwrap();
    let current = fixture.library(&other).search(&other, Search::default(), |_| {}).unwrap();
    assert_eq!(other.wait(&request).unwrap_err().kind, ErrorKind::InvalidArgument);
    assert!(!current.is_finished());
    other.wait(&current).unwrap();
    assert!(current.is_finished());
}
