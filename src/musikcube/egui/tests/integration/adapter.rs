/* these checks live beneath Library so they can hold the replacement-result
boundary precisely. real SDK requests still supply every metadata completion. */
use super::*;

// Let the renderer exercise an offline row without a second network fixture.
pub(crate) fn cached_row(c: &mut Library, index: usize) -> &mut Row {
    &mut c.window.rows.get_mut(&index).unwrap().value
}

/* hold a scan open across deterministic UI frames. */
pub(crate) fn index_event(c: &mut Library, id: u64, event: ::musikcore::IndexerEvent) {
    c.requests.inbox.borrow_mut().push(Event::Index(id, event));
}

/* drain owner-thread delivery with a bound, including cancelled request cleanup. */
fn until(c: &mut Library, ui: &egui::Context, predicate: impl Fn(&Library) -> bool) -> Result<()> {
    dispatch_until(c, ui, true, predicate)
}

fn dispatch_until(
    c: &mut Library,
    ui: &egui::Context,
    allow_track_refresh: bool,
    predicate: impl Fn(&Library) -> bool,
) -> Result<()> {
    let deadline = Instant::now() + Duration::from_secs(5);
    while Instant::now() < deadline {
        c.dispatch_events(ui, allow_track_refresh)?;
        if predicate(c) {
            return Ok(());
        }
        std::thread::park_timeout(Duration::from_millis(2));
    }
    Err("Adapter boundary check timed out.".into())
}
/* hold result/cache boundaries precisely while real SDK workers complete reads. */
pub(crate) fn run(c: &mut Library, ui: &egui::Context) -> Result<()> {
    until(c, ui, |c| c.requests.active.is_empty())?;
    let original = c.window.ids.clone();
    if original.len() < 2 {
        return Err("Adapter checks need at least two tracks.".into());
    }
    c.browse.descending = !c.browse.descending;
    c.refresh_track_order()?;
    assert!(c.browse.searching && !c.categories_loading());
    until(c, ui, |c| c.requests.active.is_empty())?;
    assert!(c.ids().iter().eq(original.iter().rev()));
    c.refresh_categories()?;
    let pages: Vec<_> = c.requests.active.keys().copied().collect();
    assert!(!pages.is_empty());
    c.browse.descending = !c.browse.descending;
    c.refresh_track_order()?;
    assert!(pages.iter().all(|ticket| c.requests.active.contains_key(ticket)));
    until(c, ui, |c| c.requests.active.is_empty())?;
    assert_eq!(c.ids(), original.as_slice());
    c.cancel_query();
    let first = c.make_result(&original[..2])?;
    c.adopt(first);
    c.window.rows.clear();
    let references = Rc::strong_count(&c.requests.inbox);
    c.read_page(0)?;
    if c.window.pending_pages.is_empty() {
        return Err("Metadata request was not queued.".into());
    }
    let reversed = c.make_result(&[original[1], original[0]])?;
    c.adopt(reversed);
    /* replacing a result must retire its page delivery even when the query
    generation is unchanged and a worker already finished the old read. */
    if !c.window.pending_pages.is_empty() {
        return Err("Replacement retained a page request from the previous result.".into());
    }
    until(c, ui, |c| Rc::strong_count(&c.requests.inbox) == references)?;
    if !c.window.rows.is_empty() || c.notice.as_ref().is_some_and(|n| n.error) {
        return Err("Retired metadata delivery changed the replacement result.".into());
    }
    c.read_page(0)?;
    until(c, ui, |c| c.row(0).is_some())?;
    if c.row(0).unwrap().id != original[1] {
        return Err("Replacement row inherited metadata from the old position.".into());
    }
    println!("ok: replacing a result retires its pending metadata deliveries");

    let restored = c.make_result(&original)?;
    c.adopt(restored);
    c.window.rows.clear();
    c.read_page(0)?;
    until(c, ui, |c| c.row(0).is_some())?;
    let title = c.row(0).unwrap().title.clone();
    cached_row(c, 0).title = "Old cached title".into();
    /* simulate the indexer's committed-batch signal, retaining visible metadata
    while a fresh typed query/page read replaces it. no music file is modified. */
    index_event(c, LOCAL, ::musikcore::IndexerEvent::Progress(72));
    c.dispatch(ui)?;
    if c.row(0).is_none_or(|r| r.title != "Old cached title") {
        return Err(
            "Indexer refresh cleared visible metadata before its replacement arrived.".into()
        );
    }
    let deadline = Instant::now() + Duration::from_secs(5);
    loop {
        c.dispatch(ui)?;
        c.viewport(0..20, ui);
        if c.row(0).is_some_and(|row| row.title == title) {
            break;
        }
        if Instant::now() >= deadline {
            return Err("Indexer update never refreshed cached track metadata.".into());
        }
        std::thread::park_timeout(Duration::from_millis(2));
    }
    /* a second commit should expose new rows without waiting for scan completion. */
    until(c, ui, |c| !c.browse.searching && !c.categories_loading())?;
    let partial = c.make_result(&original[..2])?;
    c.adopt(partial);
    index_event(c, LOCAL, ::musikcore::IndexerEvent::Progress(144));
    c.dispatch(ui)?;
    assert!(c.browse.searching, "second batch did not refresh All Tracks");

    /* select a row before dispatching the pending search result. */
    dispatch_until(c, ui, false, |c| !c.browse.searching && !c.categories_loading())?;
    assert_eq!(c.ids(), &original[..2]);
    /* with a track still selected, only the three category lists should grow. */
    c.browse.categories = Default::default();
    index_event(c, LOCAL, ::musikcore::IndexerEvent::Progress(160));
    c.dispatch_events(ui, false)?;
    assert!(!c.browse.searching);
    dispatch_until(c, ui, false, |c| !c.categories_loading())?;
    let [genres, artists, albums] = &c.browse.categories;
    assert_eq!([genres.total, artists.total, albums.total], [3, 3, 9]);
    assert_eq!(c.ids(), &original[..2]);

    index_event(c, LOCAL, ::musikcore::IndexerEvent::Progress(180));
    c.dispatch(ui)?;
    until(c, ui, |c| !c.browse.searching && !c.categories_loading())?;
    assert_eq!(c.ids(), original);

    c.browse.filter = "Artist 002".into();
    c.refresh()?;
    until(c, ui, |c| !c.browse.searching && !c.categories_loading())?;
    index_event(c, LOCAL, ::musikcore::IndexerEvent::Progress(216));
    c.dispatch(ui)?;
    assert!(!c.browse.searching && c.count() == 24);
    c.browse.filter.clear();
    index_event(c, LOCAL, ::musikcore::IndexerEvent::Finished(216));
    c.dispatch(ui)?;
    assert_eq!(c.scan_updates(LOCAL), None);
    until(c, ui, |c| !c.browse.searching && !c.categories_loading())?;
    assert_eq!(c.ids(), original);
    println!("ok: index updates replace stale metadata without clearing visible rows");

    /* a filter that matched nothing before indexing must discover new keys. */
    c.filter_category(1, "Artist 002".into());
    c.browse.categories[1].matching_keys = Some(Vec::new());
    c.refresh()?;
    assert_eq!(c.count(), 0);
    index_event(c, LOCAL, ::musikcore::IndexerEvent::Finished(216));
    c.dispatch(ui)?;
    until(c, ui, |c| !c.browse.searching && !c.categories_loading())?;
    assert_eq!(c.count(), 24);
    assert_eq!(c.browse.categories[1].name_filter, "Artist 002");
    c.filter_category(1, String::new());
    c.refresh()?;
    until(c, ui, |c| !c.browse.searching && !c.categories_loading())?;
    assert_eq!(c.ids(), original);
    println!("ok: scan completion resolves previously empty category filters");

    /* hold an already delivered SDK completion before Library processes it.
    a second keystroke edits the filter during its debounce interval. */
    c.filter_category(1, "h".into());
    c.refresh()?;
    let deadline = Instant::now() + Duration::from_secs(5);
    loop {
        c.core().dispatch().map_err(|e| e.to_string())?;
        if c.requests.inbox.borrow().iter().any(|event| {
            matches!(
                event,
                Event::Completion(Completion {
                    kind: Kind::CategoryNames(1, _),
                    ..
                })
            )
        }) {
            break;
        }
        if Instant::now() >= deadline {
            return Err("Category completion gate timed out.".into());
        }
        std::thread::park_timeout(Duration::from_millis(2));
    }
    c.filter_category(1, "he".into());
    c.dispatch(ui)?;
    assert_eq!(c.browse.categories[1].name_filter, "he");
    assert_eq!(c.ids(), original, "retired work must not replace the visible tracks");
    assert!(c.browse.categories[1].matching_keys.is_none());
    println!("ok: typing invalidates a ready category completion before the debounce expires");

    c.filter_category(1, "no-artist-matches-this-query".into());
    assert!(
        c.category_query().is_err(),
        "an unresolved name filter must not become an unfiltered action"
    );
    c.refresh()?;
    until(c, ui, |c| !c.browse.searching && !c.categories_loading())?;
    assert_eq!(c.count(), 0);
    let before = c.queue()?.ids().to_vec();
    c.run_category(c.category_query()?, CategoryAction::Play)?;
    assert_eq!(c.queue()?.ids(), before);
    c.filter_category(1, String::new());
    c.refresh()?;
    until(c, ui, |c| !c.browse.searching && !c.categories_loading() && c.count() == 72)?;
    println!("ok: pending and empty category filters never play an unconstrained selection");

    let fixture = [original[0], original[1], original[0], original[2]];
    c.create_playlist(None, "Batch positions", &fixture, "")?;
    until(c, ui, |c| {
        !c.writing() && c.browse.playlists.iter().any(|p| p.name == "Batch positions")
    })?;
    let playlist =
        c.browse.playlists.iter().find(|p| p.name == "Batch positions").unwrap().id.as_raw();
    c.navigate(View::Playlist(playlist))?;
    until(c, ui, |c| !c.browse.searching && c.count() == 4)?;
    assert_eq!(c.reorder_rows(&[0, 2], 4)?, vec![2, 3]);
    until(c, ui, |c| {
        !c.writing()
            && !c.browse.searching
            && c.ids() == [original[1], original[2], original[0], original[0]]
    })?;
    c.remove_rows(&[1, 3])?;
    until(c, ui, |c| !c.writing() && !c.browse.searching && c.ids() == [original[1], original[0]])?;
    assert!(c.remove_rows(&[0, 0]).is_err());
    c.delete(playlist)?;
    until(c, ui, |c| {
        !c.writing() && !c.browse.playlists.iter().any(|p| p.id.as_raw() == playlist)
    })?;

    /* the same track on two pages must be refreshed at both positions. */
    let last = c.page_size();
    let repeated = vec![original[0]; last + 1];
    let tracks = c.make_result(&repeated)?;
    c.playback()?.borrow_mut().replace_queue(&tracks).map_err(|e| e.to_string())?;
    c.navigate(View::Queue)?;
    until(c, ui, |c| c.ids() == repeated)?;
    c.viewport(0..last + 1, ui);
    until(c, ui, |c| c.row(0).is_some() && c.row(last).is_some() && c.totals().is_some())?;
    let revision = c.browse.revision;
    let title = c.row(0).unwrap().title.clone();
    cached_row(c, 0).title = "Old queue title".into();
    cached_row(c, last).title = "Old duplicate".into();
    c.window.summary = Some((0., 0));
    index_event(c, LOCAL, ::musikcore::IndexerEvent::Finished(72));
    c.dispatch(ui)?;
    assert_eq!(c.row(0).unwrap().title, "Old queue title");
    c.viewport(0..4, ui);
    assert!(!c.window.pending_pages.is_empty(), "queue metadata stayed cached after scan");
    until(c, ui, |c| c.row(0).unwrap().title == title && c.totals().is_some())?;
    assert_ne!(c.totals(), Some((0., 0)));
    assert_eq!(c.browse.revision, revision);
    assert_eq!(c.ids(), repeated);
    c.viewport(last..last + 1, ui);
    assert!(c.window.pending_pages.contains_key(&last));
    until(c, ui, |c| c.row(last).is_some_and(|row| row.title == title))?;
    println!("ok: a scan refreshes queue metadata and totals across duplicate positions");

    let tracks = c.make_result(&fixture)?;
    c.playback()?.borrow_mut().replace_queue(&tracks).map_err(|e| e.to_string())?;
    until(c, ui, |c| c.ids() == fixture)?;
    c.reorder_rows(&[0, 2], 4)?;
    until(c, ui, |c| c.ids() == [original[1], original[2], original[0], original[0]])?;
    c.reorder_rows(&[2, 3], 0)?;
    until(c, ui, |c| c.ids() == [original[0], original[0], original[1], original[2]])?;
    c.reorder_rows(&[0, 1], 4)?;
    until(c, ui, |c| c.ids() == [original[1], original[2], original[0], original[0]])?;
    c.remove_rows(&[1, 3])?;
    until(c, ui, |c| c.ids() == [original[1], original[0]])?;
    c.playback()?.borrow_mut().clear_queue().map_err(|e| e.to_string())?;
    c.navigate(View::Library)?;
    until(c, ui, |c| !c.browse.searching && !c.categories_loading() && c.count() == 72)?;
    println!(
        "ok: batch playlist and queue edits preserve duplicate positions and reject invalid selections"
    );
    Ok(())
}

/* an empty source playlist exposes a second source without installing a provider
or changing music files. this database belongs to the isolated test profile. */
pub(crate) fn source_scopes(c: &mut Library, ui: &egui::Context) -> Result<()> {
    let root = c.core().path(::musikcore::PathKind::Data).map_err(|e| e.to_string())?;
    let databases: Vec<_> = std::fs::read_dir(root)
        .map_err(|e| e.to_string())?
        .filter_map(|entry| entry.ok())
        .map(|entry| entry.path().join("musik.db"))
        .filter(|path| path.is_file())
        .collect();
    assert_eq!(databases.len(), 1);
    let sql = |statement: &str| -> Result<()> {
        let output = std::process::Command::new("sqlite3")
            .args(["-cmd", ".timeout 5000"])
            .arg(&databases[0])
            .arg(statement)
            .output()
            .map_err(|e| e.to_string())?;
        if !output.status.success() {
            return Err(String::from_utf8_lossy(&output.stderr).into_owned());
        }
        Ok(())
    };
    sql("INSERT INTO playlists(name,source_id) VALUES('Empty source fixture',7);")?;
    c.refresh_lists()?;
    until(c, ui, |c| !c.browse.sources_loading && c.requests.active.is_empty())?;
    let files = c.browse.sources.iter().find(|s| s.id.as_raw() == 0).unwrap().id.clone();
    let empty = c.browse.sources.iter().find(|s| s.id.as_raw() == 7).unwrap().id.clone();
    let queue = c.window.ids.clone();
    let playing = c.playing.id;
    let rows = c.window.rows.len();
    c.select_library_source(Some(empty.clone()))?;
    assert_eq!(c.browse.page, View::Queue);
    assert_eq!(c.window.ids, queue);
    assert_eq!(c.window.rows.len(), rows);
    until(c, ui, |c| c.requests.active.is_empty())?;
    assert_eq!(c.queue()?.ids(), queue);
    assert_eq!(c.playing.id, playing);
    assert_eq!(c.playback_state.transport_state, ::musikcore::PlaybackTransportState::Playing);
    /* a fresh cover request must still resolve the playing track when the
    browsing scope excludes it, rather than relying on an already loaded image. */
    c.artwork.track = (None, String::new(), String::new());
    c.update_cover()?;
    until(c, ui, |c| c.artwork.texture.is_some())?;
    assert!(c.browse.playlists.iter().any(|p| p.name == "Empty source fixture"));
    assert!(c.browse.playlists.iter().any(|p| p.name == "Renamed playlist"));
    c.navigate(View::Library)?;
    until(c, ui, |c| !c.browse.searching)?;
    assert_eq!(c.count(), 0);
    assert!(c.browse.categories.iter().all(|f| f.choices.is_empty()));
    c.create_playlist(Some(empty.clone()), "Scoped empty fixture", &[], "Created.")?;
    until(c, ui, |c| !c.writing() && c.requests.active.is_empty())?;
    let created =
        c.browse.playlists.iter().find(|p| p.name == "Scoped empty fixture").unwrap().id.as_raw();
    c.select_library_source(Some(files.clone()))?;
    until(c, ui, |c| !c.browse.searching && c.requests.active.is_empty())?;
    assert_eq!(c.count(), 72);
    assert!(c.browse.playlists.iter().any(|p| p.name == "Empty source fixture"));
    assert!(
        c.browse
            .playlists
            .iter()
            .any(|p| p.id.as_raw() == created && p.source == Some(empty.clone())),
        "a scoped refresh must preserve the other source's branch"
    );
    for source in [Some(empty), Some(files), None] {
        c.select_library_source(source)?;
    }
    until(c, ui, |c| !c.browse.searching && c.requests.active.is_empty())?;
    assert_eq!(c.count(), 72);
    assert!(c.notice.as_ref().is_none_or(|n| !n.error));
    assert_eq!(c.queue()?.ids(), queue);
    c.delete(created)?;
    until(c, ui, |c| !c.writing() && c.requests.active.is_empty())?;
    sql("DELETE FROM playlists WHERE name='Empty source fixture' AND source_id=7;")?;
    c.refresh_lists()?;
    until(c, ui, |c| c.requests.active.is_empty())?;
    println!(
        "ok: source filters refresh tracks, categories and playlists while preserving playback and queue"
    );
    Ok(())
}
