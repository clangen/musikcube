/* real services run in a child so environment/profile selection precedes all
native initialization and cannot affect the parent test runner or user's data. */
mod support;

use musikcore::*;
use std::{
    cell::RefCell,
    net::TcpListener,
    path::Path,
    process::Command,
    rc::Rc,
    time::{Duration, Instant},
};

const NULL_OUTPUT: &str = "Null Output";
const FIXTURE_FILENAME: &str = "Silence.wav";

/* drive completions without an executor, with a bound for broken callbacks. */
#[track_caller]
fn until(context: &Context, ready: impl Fn() -> bool) {
    let deadline = Instant::now() + Duration::from_secs(20);
    while !ready() {
        context.dispatch().unwrap();
        assert!(Instant::now() < deadline, "runtime operation timed out");
        if ready() {
            return;
        }
        std::thread::park_timeout(Duration::from_millis(2));
    }
}
/* the callback keeps the result slot alive without exposing native userdata. */
fn receive<T: 'static>(
    context: &Context,
    submit: impl FnOnce(Box<dyn FnOnce(Result<T>)>) -> Result<Request>,
) -> Result<T> {
    let result = Rc::new(RefCell::new(None));
    let out = result.clone();
    let request = submit(Box::new(move |value| *out.borrow_mut() = Some(value)))?;
    context.wait(&request)?;
    result.borrow_mut().take().expect("completion did not run")
}

fn take_scan_completion(indexer: &Indexer) -> bool {
    indexer.take_events().iter().any(|event| matches!(event, IndexerEvent::Finished(_)))
}

fn fixture_indexed(context: &Context, library: &Library) -> bool {
    let tracks = receive(context, |done| library.search(context, Search::default(), done)).unwrap();
    if tracks.is_empty() {
        return false;
    }
    let range = TrackRange {
        limit: tracks.len(),
        fields: &[track_fields::FILENAME],
        ..Default::default()
    };
    let page = receive(context, |done| tracks.read(context, range, done)).unwrap();
    page.rows().any(|row| {
        row.get(0).unwrap().is_some_and(|name| Path::new(name).ends_with(FIXTURE_FILENAME))
    })
}

/* generate silent PCM instead of downloading fixtures or requiring ffmpeg. */
fn wav(path: &Path) {
    let samples = vec![0u8; 8000 * 2 * 3];
    let mut bytes = Vec::new();
    bytes.extend_from_slice(b"RIFF");
    bytes.extend_from_slice(&(36u32 + samples.len() as u32).to_le_bytes());
    bytes.extend_from_slice(b"WAVEfmt ");
    bytes.extend_from_slice(&16u32.to_le_bytes());
    bytes.extend_from_slice(&1u16.to_le_bytes());
    bytes.extend_from_slice(&1u16.to_le_bytes());
    bytes.extend_from_slice(&8000u32.to_le_bytes());
    bytes.extend_from_slice(&16000u32.to_le_bytes());
    bytes.extend_from_slice(&2u16.to_le_bytes());
    bytes.extend_from_slice(&16u16.to_le_bytes());
    bytes.extend_from_slice(b"data");
    bytes.extend_from_slice(&(samples.len() as u32).to_le_bytes());
    bytes.extend_from_slice(&samples);
    std::fs::write(path, bytes).unwrap();
}

#[test]
fn server_settings_round_trip() {
    if std::env::var_os("MUSIKCORE_RUST_SERVER_TEST_CHILD").is_some() {
        let mut context =
            Context::builder().plugin_directory(default_plugin_directory()).build().unwrap();
        use musikcore::SettingValue::{Boolean, Integer, Text};
        const SERVER_ID: &str = "9fc897a3-dfd5-4524-a0fc-b02f46aea4a9";
        let mut plugins = context.plugins();
        let values = [
            ("websocket_server_enabled", Boolean(false)),
            ("http_server_enabled", Boolean(false)),
            ("transcoder_cache_count", Integer(7)),
            ("password", Text("rust server fixture".into())),
        ];
        plugins.write_settings(SERVER_ID, &values).unwrap();
        let settings = plugins.settings(SERVER_ID).unwrap();
        for (key, value) in &values {
            assert_eq!(&settings.iter().find(|setting| setting.key == *key).unwrap().value, value);
        }
        let invalid =
            [("websocket_server_port", Integer(0)), ("transcoder_cache_count", Integer(11))];
        assert!(plugins.write_settings(SERVER_ID, &invalid).is_err());
        assert_eq!(plugins.settings(SERVER_ID).unwrap(), settings);

        let metadata = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let audio = TcpListener::bind(("127.0.0.1", 0)).unwrap();
        let metadata_port = metadata.local_addr().unwrap().port();
        let audio_port = audio.local_addr().unwrap().port();
        drop((metadata, audio));
        plugins
            .write_settings(
                SERVER_ID,
                &[
                    ("websocket_server_port", Integer(i32::from(metadata_port))),
                    ("http_server_port", Integer(i32::from(audio_port))),
                    ("use_ipv6", Boolean(false)),
                    ("websocket_server_enabled", Boolean(true)),
                    ("http_server_enabled", Boolean(true)),
                ],
            )
            .unwrap();
        plugins.apply_settings(SERVER_ID).unwrap();
        /* applying settings starts listener workers; wait for their sockets,
        rather than racing the first connection against thread startup. */
        for port in [metadata_port, audio_port] {
            let deadline = Instant::now() + Duration::from_secs(5);
            loop {
                match std::net::TcpStream::connect(("127.0.0.1", port)) {
                    Ok(_) => break,
                    Err(error) => {
                        assert!(Instant::now() < deadline, "listener {port}: {error}");
                        std::thread::park_timeout(Duration::from_millis(2));
                    }
                }
            }
        }
        plugins
            .write_settings(
                SERVER_ID,
                &[
                    ("websocket_server_enabled", Boolean(false)),
                    ("http_server_enabled", Boolean(false)),
                ],
            )
            .unwrap();
        plugins.apply_settings(SERVER_ID).unwrap();
        context.shutdown().unwrap();
        return;
    }

    let profile = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../../build/binding-runtime")
        .join(format!("server-{}", std::process::id()));
    let config = profile.join("musikcube");
    std::fs::create_dir_all(&config).unwrap();
    std::fs::write(
        config.join("plugin_remoteserver.json"),
        r#"{"websocket_server_enabled":false,"http_server_enabled":false}"#,
    )
    .unwrap();
    let result = support::child_output(
        Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "server_settings_round_trip", "--nocapture"])
            .env("MUSIKCORE_RUST_SERVER_TEST_CHILD", "1")
            .env("XDG_CONFIG_HOME", &profile)
            .env("APPDATA", &profile)
            .env("MUSIKCUBE_GUI_CONFIG", &profile),
    );
    std::fs::remove_dir_all(&profile).unwrap();
    assert!(
        result.status.success(),
        "{}\n{}",
        String::from_utf8_lossy(&result.stdout),
        String::from_utf8_lossy(&result.stderr)
    );
}

#[test]
fn runtime_contracts() {
    /* the parent creates a fresh profile and disables server listeners before
    plugin discovery. the child may only touch files inside this directory. */
    if let Some(profile) = std::env::var_os("MUSIKCORE_RUST_TEST_CHILD") {
        exercise(Path::new(&profile));
        return;
    }
    let profile = Path::new(env!("CARGO_MANIFEST_DIR"))
        .join("../../build/binding-runtime")
        .join(std::process::id().to_string());
    let config = profile.join("musikcube");
    std::fs::create_dir_all(&config).unwrap();
    /* the transport selects its driver at startup. set the preference before
    starting the child so playback does not require an audio device. */
    std::fs::write(config.join("playback.json"), format!(r#"{{"OutputPlugin":"{NULL_OUTPUT}"}}"#))
        .unwrap();
    std::fs::write(
        config.join("plugin_remoteserver.json"),
        r#"{"websocket_server_enabled":false,"http_server_enabled":false}"#,
    )
    .unwrap();
    let result = support::child_output(
        Command::new(std::env::current_exe().unwrap())
            .args(["--exact", "runtime_contracts", "--nocapture"])
            .env("MUSIKCORE_RUST_TEST_CHILD", &profile)
            .env("XDG_CONFIG_HOME", &profile)
            .env("APPDATA", &profile)
            .env("MUSIKCUBE_GUI_CONFIG", &profile),
    );
    std::fs::remove_dir_all(&profile).unwrap();
    assert!(
        result.status.success(),
        "{}\n{}",
        String::from_utf8_lossy(&result.stdout),
        String::from_utf8_lossy(&result.stderr)
    );
}

/* one runtime deliberately exercises cross-service ownership and shutdown,
rather than resetting the process between every small configuration change. */
fn exercise(profile: &Path) {
    let mut context = Context::builder()
        .plugin_directory(default_plugin_directory())
        .logging(true)
        .build()
        .unwrap();
    assert!(context.services().unwrap().contains(Services::ALL));

    /* the request dispatcher must not borrow another context's engine. */
    {
        let tab = Context::builder().services(Services::NONE).build().unwrap();
        let _events = tab.events().unwrap();
        assert_eq!(tab.plugins().list().unwrap_err().kind, ErrorKind::Unsupported);
        assert_eq!(tab.output().reload().unwrap_err().kind, ErrorKind::Unsupported);
        assert_eq!(
            tab.visualizers().set_spectrum_enabled(true).unwrap_err().kind,
            ErrorKind::Unsupported
        );
        let enabled = context.equalizer().state().unwrap().enabled;
        assert_eq!(tab.equalizer().set_enabled(!enabled).unwrap_err().kind, ErrorKind::Unsupported);
        assert_eq!(context.equalizer().state().unwrap().enabled, enabled);
    }

    /* diagnostics are copied during dispatch, not retained as native views. */
    context.log(LogLevel::Info, "rust-bindings", "owned diagnostic").unwrap();
    let deadline = Instant::now() + Duration::from_secs(10);
    let mut logged = false;
    while !logged {
        context.dispatch().unwrap();
        logged = context
            .take_logs()
            .iter()
            .any(|entry| entry.tag == "rust-bindings" && entry.message == "owned diagnostic");
        assert!(Instant::now() < deadline, "diagnostic was not delivered");
        if !logged {
            std::thread::park_timeout(Duration::from_millis(2));
        }
    }
    assert_eq!(context.library_status().unwrap().kind, SelectedLibrary::Local);
    assert!(context.path(PathKind::Data).unwrap().starts_with(profile));
    assert_eq!(
        context.locale().translate("rust-bindings-missing-key").unwrap(),
        "rust-bindings-missing-key"
    );
    assert_eq!(
        context.locale().integer("rust-bindings-missing-key").unwrap_err().kind,
        ErrorKind::NotFound
    );
    assert!(context.visualizers().list().is_ok());
    assert_eq!(context.visualizers().spectrum().unwrap_err().kind, ErrorKind::NotFound);
    context.set_preamp(1.0).unwrap();
    context.set_replay_gain(ReplayGain::Album).unwrap();
    assert_eq!(context.gain_settings().unwrap().preamp_db, 1.0);
    assert_eq!(context.gain_settings().unwrap().replay_gain, ReplayGain::Album);

    /* verify the fixture selected Null before exercising output settings. */
    let output = context.output().configuration().unwrap();
    assert_eq!(output.selected_driver, NULL_OUTPUT);
    context.output().select_driver(NULL_OUTPUT).unwrap();
    assert_eq!(
        context
            .output()
            .select_device(NULL_OUTPUT, OutputDeviceSelection::Device(""))
            .unwrap_err()
            .kind,
        ErrorKind::InvalidArgument
    );
    assert_eq!(
        context
            .output()
            .select_device("not a driver", OutputDeviceSelection::SystemDefault)
            .unwrap_err()
            .kind,
        ErrorKind::NotFound
    );
    context.output().select_device(NULL_OUTPUT, OutputDeviceSelection::SystemDefault).unwrap();
    assert_eq!(context.output().configuration().unwrap().selected_device, None);
    assert_eq!(
        context.output().select_driver("not a driver").unwrap_err().kind,
        ErrorKind::NotFound
    );

    /* union variants round-trip and invalid batches leave prior values intact. */
    assert!(context.named_settings("invalid\0suffix").is_err());
    {
        let mut layout = context.named_settings("test.layout").unwrap();
        layout.write_custom(&[("columns", SettingValue::Integer(3))]).unwrap();
        layout.save().unwrap();
    }
    let layout = context.named_settings("test.layout").unwrap();
    assert_eq!(
        layout.read_custom("columns", SettingValue::Integer(0)).unwrap(),
        SettingValue::Integer(3)
    );
    drop(layout);
    let mut settings = context.settings(SettingScope::Session).unwrap();
    let entries = [
        ("rust_bool", SettingValue::Boolean(true)),
        ("rust_int", SettingValue::Integer(-42)),
        ("rust_number", SettingValue::Number(1.25)),
        ("rust_text", SettingValue::Text("音楽 🎵".into())),
    ];
    settings.write_custom(&entries).unwrap();
    for (key, value) in &entries {
        assert_eq!(settings.read_custom(key, value.clone()).unwrap(), *value);
    }
    assert!(settings.keys().unwrap().contains(&"rust_text".to_owned()));
    assert!(
        settings
            .write_custom(&[
                ("rust_int", SettingValue::Integer(99)),
                ("rust_number", SettingValue::Number(f64::NAN))
            ])
            .is_err()
    );
    assert_eq!(
        settings.read_custom("rust_int", SettingValue::Integer(0)).unwrap(),
        SettingValue::Integer(-42)
    );
    settings.save().unwrap();
    drop(settings);
    let threads = musikcore::SettingKey::integer("TestThreads");
    context.write_setting(threads, 3).unwrap();
    assert_eq!(context.read_setting(threads, 1).unwrap(), 3);
    assert_eq!(
        context
            .settings(threads.scope())
            .unwrap()
            .read_custom(threads.as_str(), SettingValue::Integer(1))
            .unwrap(),
        SettingValue::Integer(3)
    );

    /* plugin schemas copy callback-scoped data, and EQ rejects nonfinite gains. */
    let plugins = context.plugins().list().unwrap();
    assert!(!plugins.is_empty());
    let mut schemas = 0;
    for plugin in plugins.iter().filter(|p| !p.id.is_empty()) {
        match context.plugins().settings(&plugin.id) {
            Ok(settings) => {
                schemas += 1;
                assert!(settings.iter().all(|s| !s.key.is_empty()));
            }
            Err(error) => assert_eq!(error.kind, ErrorKind::Unsupported),
        }
    }
    assert!(schemas > 0);
    assert_eq!(context.equalizer().state().unwrap().bands.len(), EQUALIZER_BAND_COUNT);
    context.equalizer().set_gains(&[0.0; EQUALIZER_BAND_COUNT]).unwrap();
    assert!(context.equalizer().set_gains(&[f64::NAN; EQUALIZER_BAND_COUNT]).is_err());

    /* real decoder/tag plugins index a WAV. a second event view must not steal
    the first one's callback, and dropping a view permits opening another. */
    let media = profile.join("media");
    std::fs::create_dir_all(&media).unwrap();
    wav(&media.join(FIXTURE_FILENAME));
    let library = context.default_local_library().unwrap();
    assert!(library.same_library(&context.library().unwrap()));
    {
        let mut indexer = library.indexer(&context).unwrap();
        let other_indexer = library.indexer(&context).unwrap();
        let extra = Library::open_local(&context, &profile.join("extra"), LibraryAccess::ReadWrite)
            .unwrap();
        let mut extra_indexer = extra.indexer(&context).unwrap();
        context.set_library(Some(&extra)).unwrap();
        assert!(context.default_local_library().unwrap().same_library(&library));
        assert!(context.library().unwrap().same_library(&extra));

        /* selection changes must not redirect a path edit or an explicit scan. */
        let path = media.to_str().unwrap();
        indexer.add_path(path).unwrap();
        let paths = indexer.paths().unwrap();
        assert_eq!(paths.len(), 1);
        assert_eq!(Path::new(&paths[0]), media);
        assert!(extra_indexer.paths().unwrap().is_empty());
        receive(&context, |done| indexer.schedule_with_completion(Scan::All, done)).unwrap();
        assert!(fixture_indexed(&context, &library));
        assert!(take_scan_completion(&indexer));
        assert!(take_scan_completion(&other_indexer));
        assert_eq!(indexer.state().unwrap(), IndexerState::Idle);
        indexer.cancel().unwrap();

        extra_indexer.set_paths(&paths).unwrap();
        receive(&context, |done| extra_indexer.schedule_with_completion(Scan::Rebuild, done))
            .unwrap();
        assert!(fixture_indexed(&context, &extra));
        extra_indexer.remove_path(path).unwrap();
        assert!(extra_indexer.paths().unwrap().is_empty());
        assert_eq!(indexer.paths().unwrap(), paths);
        context.set_library(Some(&library)).unwrap();
    }
    drop(library.indexer(&context).unwrap());
    source_scopes(&context, &library);
    /* removable media may add tracks independently of this test's file fixture. */
    let sources = receive(&context, |done| library.sources(&context, done)).unwrap();
    let files = sources.iter().find(|source| source.id.as_raw() == 0).unwrap();
    library
        .set_scope(&LibraryScope {
            sources: Some(vec![files.id.clone()]),
        })
        .unwrap();
    let tracks =
        receive(&context, |done| library.search(&context, Search::default(), done)).unwrap();
    assert_eq!(tracks.len(), 1);
    let id = tracks.id(0).unwrap();
    let track = tracks.track(0).unwrap();
    receive(&context, |done| track.set_rating(&context, 4, done)).unwrap();
    let page = receive(&context, |done| {
        track.read(
            &context,
            &[musikcore::track_fields::TITLE, musikcore::track_fields::RATING],
            done,
        )
    })
    .unwrap();
    assert_eq!(page.row(0).unwrap().get(1).unwrap(), Some("4"));
    assert_eq!(page.total(), 1);
    let rating_selection = [CategorySelection::new(track_fields::RATING, 4)];
    let filter = LibraryFilter {
        selections: &rating_selection,
        ..Default::default()
    };
    let rated = receive(&context, |done| {
        library.search(
            &context,
            Search {
                filter,
                ..Default::default()
            },
            done,
        )
    })
    .unwrap();
    assert_eq!(rated.len(), 1);
    let mut ratings = RelatedCategoriesQuery::new(track_fields::RATING);
    ratings.anchor_key = Some(4);
    let rating_page =
        receive(&context, |done| library.get_related_categories(&context, &ratings, done)).unwrap();
    assert!(rating_page.entries.iter().any(|category| category.key == 4));
    assert!(rating_page.anchor_index.is_some());
    let zero_selection = [CategorySelection::new(track_fields::RATING, 0)];
    let zero = receive(&context, |done| {
        library.search(
            &context,
            Search {
                filter: LibraryFilter {
                    selections: &zero_selection,
                    ..Default::default()
                },
                ..Default::default()
            },
            done,
        )
    })
    .unwrap();
    assert_eq!(zero.len(), 0);
    let lookup = CategoryNameQuery::new(track_fields::ARTIST);
    let names =
        receive(&context, |done| library.filter_categories_by_name(&context, &lookup, done))
            .unwrap();
    assert!(names.entries.len() <= names.total);
    let mut query = RelatedCategoriesQuery::new(track_fields::ARTIST);
    query.limit = 1;
    let first =
        receive(&context, |done| library.get_related_categories(&context, &query, done)).unwrap();
    assert_eq!(first.entries.len(), 1);
    assert_eq!(first.total, 1);
    let mut filtered = query.clone();
    filtered.anchor_key = Some(first.entries[0].key);
    filtered.name_filter = "no-category-has-this-name-49d641";
    let names = receive(&context, |done| library.get_related_categories(&context, &filtered, done))
        .unwrap();
    assert!(names.entries.is_empty());
    assert_eq!(names.total, 0);
    assert_eq!(names.anchor_index, None);

    {
        query.anchor_key = Some(first.entries[0].key);
        query.offset = 20;
        let beyond =
            receive(&context, |done| library.get_related_categories(&context, &query, done))
                .unwrap();
        assert!(beyond.entries.is_empty());
        assert_eq!(beyond.total, 1);
        assert_eq!(beyond.anchor_index, Some(0));
    }
    let empty_page = receive(&context, |done| {
        library.query(
            &context,
            musikcore::LibraryFilter::default(),
            TrackRange {
                offset: 20,
                limit: 1,
                ..Default::default()
            },
            done,
        )
    })
    .unwrap();
    assert!(empty_page.is_empty());
    assert_eq!(empty_page.total(), 1);
    assert!(!receive(&context, |done| library.category_fields(&context, done)).unwrap().is_empty());
    assert!(!receive(&context, |done| library.albums(&context, "", done)).unwrap().is_empty());

    /* two views receive the same changes independently. */
    smart_playlists(&context, &library, &files.id);
    let events = context.events().unwrap();
    let other_events = context.events().unwrap();

    /* saved playlists retain order and duplicates through create, rename,
    append, open and delete, with a useful ID returned to the creator. */
    let track_id = tracks.track_id(0).unwrap();
    assert_eq!(track.track_id().unwrap(), track_id);
    assert_eq!(track.library().unwrap().track_id_from_raw(id).unwrap(), track_id);
    let playlist = receive(&context, |done| {
        library.create_playlist(
            &context,
            "Rust playlist",
            &[track_id.clone(), track_id.clone()],
            done,
        )
    })
    .unwrap();
    let playlist = playlist.unwrap();
    let alias = context.library().unwrap();
    assert!(alias.same_library(&library));
    assert_eq!(alias.track_id_from_raw(id).unwrap(), track_id);
    let other = Library::open_local(&context, profile, LibraryAccess::ReadOnly).unwrap();
    let foreign_track = other.track_id_from_raw(id).unwrap();
    assert_eq!(
        library
            .append_playlist(&context, &playlist, &[foreign_track], |_| unreachable!())
            .err()
            .unwrap()
            .kind,
        ErrorKind::InvalidArgument
    );
    assert_eq!(
        other.playlist(&context, &playlist, |_| unreachable!()).err().unwrap().kind,
        ErrorKind::InvalidArgument
    );
    assert_eq!(
        receive(&context, |done| library.playlist(&context, &playlist, done))
            .unwrap()
            .ids()
            .collect::<Vec<_>>(),
        [id, id]
    );
    receive(&context, |done| library.rename_playlist(&context, &playlist, "Renamed", done))
        .unwrap();
    receive(&context, |done| {
        library.append_playlist(&context, &playlist, std::slice::from_ref(&track_id), done)
    })
    .unwrap();
    receive(&context, |done| library.move_playlist_rows(&context, &playlist, &[0, 2], 3, done))
        .unwrap();
    receive(&context, |done| library.remove_playlist_rows(&context, &playlist, &[0, 2], done))
        .unwrap();
    assert_eq!(
        receive(&context, |done| library.playlist(&context, &playlist, done)).unwrap().len(),
        1
    );
    receive(&context, |done| {
        library.replace_playlist_tracks(&context, &playlist, std::slice::from_ref(&track_id), done)
    })
    .unwrap();
    assert_eq!(
        receive(&context, |done| library.playlist(&context, &playlist, done))
            .unwrap()
            .ids()
            .collect::<Vec<_>>(),
        [id]
    );
    assert!(
        receive(&context, |done| library.playlists(&context, done))
            .unwrap()
            .iter()
            .any(|p| p.name == "Renamed")
    );

    /* row revisions protect queue edits even when IDs happen to be identical. */
    let mut playback = context.playback().unwrap();
    context.configure_playback_destination(PlaybackDestination::Local).unwrap();
    assert_eq!(playback.status().unwrap().availability, PlaybackAvailability::Ready);
    let duplicate = library.make_tracks(&[id, id, id]).unwrap();
    playback.replace_queue(&duplicate).unwrap();
    let queue = playback.queue().unwrap();
    assert_eq!(queue.len(), 3);
    assert_eq!(queue.ids(), [id, id, id]);
    playback.move_row(&queue, 0, 2).unwrap();
    assert_eq!(playback.remove_row(&queue, 0).unwrap_err().kind, ErrorKind::StaleSnapshot);
    assert!(!playback.queue().unwrap().same_rows(&queue));
    /* typed insertion positions exclude the unsupported PlayNow combination. */
    playback.insert(&tracks, InsertPosition::Append).unwrap();
    playback.insert(&tracks, InsertPosition::Prepend).unwrap();
    playback.insert(&tracks, InsertPosition::PlayNext).unwrap();
    assert_eq!(playback.queue().unwrap().ids().len(), 6);
    playback.play(&tracks, 0).unwrap();
    until(&context, || {
        playback.state().unwrap().transport_state == PlaybackTransportState::Playing
    });
    assert_eq!(playback.current_track().unwrap().id(), id);
    assert_eq!(playback.current_metadata().unwrap().len(), 1);
    playback.control(PlaybackCommand::SetVolume(musikcore::Volume::new(0.375).unwrap())).unwrap();
    assert_eq!(playback.state().unwrap().volume, 0.375);
    playback.control(PlaybackCommand::SeekTo(std::time::Duration::ZERO)).unwrap();
    playback.control(PlaybackCommand::Stop).unwrap();
    receive(&context, |done| library.delete_playlist(&context, &playlist, done)).unwrap();

    context.dispatch().unwrap();
    let delivered = events.take_events();
    assert_eq!(delivered, other_events.take_events());
    assert!(delivered.iter().any(|event| matches!(
        event,
        ContextEvent::PlaylistChanged {
            event: PlaylistEvent::Created,
            ..
        }
    )));
    assert!(delivered.iter().any(|event| matches!(
        event,
        ContextEvent::PlaylistChanged {
            event: PlaylistEvent::Deleted,
            ..
        }
    )));
    drop(events);
    drop(context.events().unwrap());

    /* URI playback does not need a track result or library metadata. */
    let mut player = Player::new(&context).unwrap();
    assert_eq!(musikcore::Volume::new(f64::NAN).unwrap_err().kind, ErrorKind::InvalidArgument);
    assert_eq!(musikcore::Volume::new(1.01).unwrap_err().kind, ErrorKind::InvalidArgument);
    player.set_volume(musikcore::Volume::new(0.5).unwrap()).unwrap();
    player.play(media.join(FIXTURE_FILENAME).to_str().unwrap()).unwrap();
    until(&context, || player.snapshot().unwrap().state == PlayerState::Playing);
    player.pause().unwrap();
    player.resume().unwrap();
    player.stop().unwrap();

    /* authenticated loopback reads exercise the actual safe remote binding,
    including reuse of the same library and playlist after reconnect. */
    let metadata = TcpListener::bind(("127.0.0.1", 0)).unwrap();
    let audio = TcpListener::bind(("127.0.0.1", 0)).unwrap();
    let metadata_port = metadata.local_addr().unwrap().port();
    let audio_port = audio.local_addr().unwrap().port();
    let password = "rust test password";
    drop(metadata);
    drop(audio);
    const SERVER_ID: &str = "9fc897a3-dfd5-4524-a0fc-b02f46aea4a9";
    {
        use musikcore::SettingValue::{Boolean, Integer, Text};
        let mut plugins = context.plugins();
        /* an invalid later setting must not save an earlier change. */
        let before = plugins.settings(SERVER_ID).unwrap();
        let invalid = [("http_server_enabled", Boolean(true)), ("http_server_port", Integer(0))];
        assert!(plugins.write_settings(SERVER_ID, &invalid).is_err());
        assert_eq!(plugins.settings(SERVER_ID).unwrap(), before);
        for (key, value) in [
            ("websocket_server_port", Integer(i32::from(metadata_port))),
            ("http_server_port", Integer(i32::from(audio_port))),
            ("password", Text(password.into())),
            ("websocket_server_enabled", Boolean(true)),
            ("http_server_enabled", Boolean(true)),
        ] {
            plugins.write_setting(SERVER_ID, key, value).unwrap();
        }
        plugins.apply_settings(SERVER_ID).unwrap();
    }
    let mut remote = RemoteSession::new(RemoteSessionOptions {
        host: "127.0.0.1",
        password,
        websocket_port: metadata_port,
        http_port: audio_port,
        ..Default::default()
    })
    .unwrap();
    assert_eq!(
        receive(&context, |done| remote.connect(&context, done)).unwrap(),
        RemoteState::Connected
    );
    let remote_library = remote.library().unwrap();
    let remote_sources = receive(&context, |done| remote_library.sources(&context, done)).unwrap();
    let remote_files = remote_sources.iter().find(|source| source.id.as_raw() == 0).unwrap();
    remote_library
        .set_scope(&LibraryScope {
            sources: Some(vec![remote_files.id.clone()]),
        })
        .unwrap();
    let remote_tracks =
        receive(&context, |done| remote_library.search(&context, Search::default(), done)).unwrap();
    assert_eq!(remote_tracks.len(), 1);
    assert_eq!(
        receive(&context, |done| remote_tracks.read(
            &context,
            TrackRange {
                fields: &[musikcore::track_fields::TITLE],
                ..Default::default()
            },
            done
        ))
        .unwrap()
        .len(),
        1
    );
    smart_playlists(&context, &remote_library, &remote_files.id);
    let old_track = remote_tracks.track(0).unwrap().track_id().unwrap();
    let playlist = receive(&context, |done| {
        remote_library.create_playlist(
            &context,
            "Reconnect",
            std::slice::from_ref(&old_track),
            done,
        )
    })
    .unwrap()
    .unwrap();
    remote.disconnect().unwrap();
    assert!(
        receive(&context, |done| remote_library.search(&context, Search::default(), done)).is_err()
    );
    assert_eq!(
        receive(&context, |done| remote.connect(&context, done)).unwrap(),
        RemoteState::Connected
    );
    assert!(remote_library.same_library(&remote.library().unwrap()));
    let filters = remote_library.scope().unwrap().sources.unwrap();
    assert_eq!(filters[0].as_raw(), 0);
    let refreshed =
        receive(&context, |done| remote_library.search(&context, Search::default(), done)).unwrap();
    assert_eq!(refreshed.track_id(0).unwrap(), old_track);
    /* request the first typed ID from this list only after reconnecting. */
    assert_eq!(remote_tracks.track_id(0).unwrap(), old_track);
    assert_eq!(remote_tracks.track(0).unwrap().track_id().unwrap(), old_track);
    receive(&context, |done| {
        remote_library.rename_playlist(&context, &playlist, "Still here", done)
    })
    .unwrap();
    let saved =
        receive(&context, |done| remote_library.playlist(&context, &playlist, done)).unwrap();
    assert_eq!(saved.track_id(0), refreshed.track_id(0));
    receive(&context, |done| remote_library.delete_playlist(&context, &playlist, done)).unwrap();
    let reused = receive(&context, |done| {
        remote_library.create_playlist(&context, "Retained track", &[old_track], done)
    })
    .unwrap()
    .unwrap();
    receive(&context, |done| remote_library.delete_playlist(&context, &reused, done)).unwrap();
    remote.disconnect().unwrap();
    {
        let mut plugins = context.plugins();
        plugins
            .write_setting(
                SERVER_ID,
                "websocket_server_enabled",
                musikcore::SettingValue::Boolean(false),
            )
            .unwrap();
        plugins
            .write_setting(
                SERVER_ID,
                "http_server_enabled",
                musikcore::SettingValue::Boolean(false),
            )
            .unwrap();
        plugins.apply_settings(SERVER_ID).unwrap();
    }

    /* retained transport handles become inert on shutdown, while independently
    owned pages remain readable and all handles stay safely droppable. */
    /* retaining views must not keep the runtime alive or leave native callbacks
    installed. closed views also cannot interfere with a later context. */
    let retired_indexer = library.indexer(&context).unwrap();
    let retired_events = context.events().unwrap();
    context.shutdown().unwrap();
    assert_eq!(retired_indexer.state().unwrap_err().kind, ErrorKind::Closed);
    assert_eq!(retired_indexer.paths().unwrap_err().kind, ErrorKind::Closed);
    assert_eq!(player.snapshot().unwrap_err().kind, ErrorKind::NotFound);
    assert_eq!(playback.state().unwrap_err().kind, ErrorKind::NotFound);
    assert_eq!(context.output().configuration().unwrap_err().kind, ErrorKind::Closed);
    assert_eq!(page.len(), 1);
    player.close().unwrap();
    player.close().unwrap();
    assert_eq!(player.snapshot().unwrap_err().kind, ErrorKind::Closed);
    context.close().unwrap();
    drop(remote);
    drop(player);
    drop(playback);
    drop(retired_indexer);
    drop(retired_events);
}

/* use the managed library, which supports source discovery, in the child's
isolated profile. an empty source-owned playlist represents an available source
with no tracks, without installing a synthetic provider in the user's SDK. */
fn source_scopes(context: &Context, library: &Library) {
    let directory = context.path(PathKind::Data).unwrap();
    let libraries: Vec<_> = std::fs::read_dir(&directory)
        .unwrap()
        .map(|entry| entry.unwrap().path())
        .filter(|path| path.join("musik.db").is_file())
        .collect();
    assert_eq!(libraries.len(), 1);
    let directory = &libraries[0];
    let database = directory.join("musik.db");
    let sql = |statement: &str| {
        let output = Command::new("sqlite3")
            .arg("-cmd")
            .arg(".timeout 5000")
            .arg(&database)
            .arg(statement)
            .output()
            .unwrap();
        assert!(output.status.success(), "{}", String::from_utf8_lossy(&output.stderr));
    };
    sql("INSERT INTO playlists(name,source_id) VALUES('Rust scope fixture',7);");
    let sources = receive(context, |done| library.sources(context, done)).unwrap();
    let files = sources.iter().find(|source| source.id.as_raw() == 0).unwrap();
    let empty = sources.iter().find(|source| source.id.as_raw() == 7).unwrap();
    assert_eq!(files.label, "Music files");
    assert_eq!(library.scope().unwrap(), LibraryScope::default());

    let stale = Rc::new(RefCell::new(None));
    let result = stale.clone();
    let pending = library
        .search(context, Search::default(), move |reply| {
            *result.borrow_mut() = Some(reply.err().unwrap().kind);
        })
        .unwrap();
    let selected = LibraryScope {
        sources: Some(vec![empty.id.clone()]),
    };
    library.set_scope(&selected).unwrap();
    let captured = library.scope().unwrap();
    assert_eq!(captured, selected);
    // The browser is filtered to an empty source. A global smart playlist
    // must still be able to count the tracks in the Files source.
    use musikcore::predicates::{Predicate, PredicateScope, TrackPredicateQuery};
    let all = TrackPredicateQuery {
        predicate: Predicate::MatchAll,
        order: Sort::Album,
        max_tracks: None,
    };
    let count = |scope| {
        receive(context, |done| library.open_track_predicate_query(context, scope, &all, done))
            .unwrap()
            .len()
    };
    assert_eq!(count(PredicateScope::Browsing), 0);
    assert!(count(PredicateScope::Global) > 0);
    assert!(count(PredicateScope::Source(&files.id)) > 0);
    /* refresh immediately, even if the previous search is still leaving the worker. */
    assert!(
        receive(context, |done| library.search(context, Search::default(), done))
            .unwrap()
            .is_empty()
    );
    context.wait(&pending).unwrap();
    assert_eq!(*stale.borrow(), Some(ErrorKind::Cancelled));
    assert!(
        receive(context, |done| library.sources(context, done))
            .unwrap()
            .iter()
            .any(|source| source.id == files.id)
    );

    let foreign = Library::open_local(context, directory, LibraryAccess::ReadOnly).unwrap();
    assert_eq!(foreign.set_scope(&selected).unwrap_err().kind, ErrorKind::InvalidArgument);
    assert_eq!(foreign.scope().unwrap(), LibraryScope::default());
    assert_eq!(
        foreign
            .create_source_playlist(context, &empty.id, "Foreign source", &[], |_| {
                panic!("rejected source must not reach a callback");
            })
            .err()
            .unwrap()
            .kind,
        ErrorKind::InvalidArgument
    );
    library
        .set_scope(&LibraryScope {
            sources: Some(vec![files.id.clone()]),
        })
        .unwrap();
    let retained =
        receive(context, |done| library.search(context, Search::default(), done)).unwrap();
    assert_eq!(retained.len(), 1);
    let track = retained.track_id(0).unwrap();
    assert_eq!(
        receive(context, |done| library.create_source_playlist(
            context,
            &empty.id,
            "Wrong source",
            std::slice::from_ref(&track),
            done
        ))
        .unwrap_err()
        .kind,
        ErrorKind::InvalidArgument
    );
    let owned = receive(context, |done| {
        library.create_source_playlist(
            context,
            &files.id,
            "Files owned",
            &[track.clone(), track.clone()],
            done,
        )
    })
    .unwrap()
    .unwrap();
    let global =
        receive(context, |done| library.create_playlist(context, "Global ownership", &[], done))
            .unwrap()
            .unwrap();
    assert!(
        !receive(context, |done| library.playlists(context, done))
            .unwrap()
            .iter()
            .any(|playlist| playlist.name == "Wrong source")
    );
    library
        .set_scope(&LibraryScope {
            sources: Some(Vec::new()),
        })
        .unwrap();
    assert!(
        receive(context, |done| library.search(context, Search::default(), done))
            .unwrap()
            .is_empty()
    );
    assert_eq!(retained.len(), 1);
    library.set_scope(&LibraryScope::default()).unwrap();
    assert_eq!(captured, selected);
    let playlists = receive(context, |done| library.playlists(context, done)).unwrap();
    assert_eq!(playlists.iter().find(|p| p.id == owned).unwrap().source.as_ref(), Some(&files.id));
    assert_eq!(
        playlists.iter().find(|p| p.name == "Rust scope fixture").unwrap().source.as_ref(),
        Some(&empty.id)
    );
    assert!(playlists.iter().find(|p| p.id == global).unwrap().source.is_none());
    receive(context, |done| library.delete_playlist(context, &global, done)).unwrap();
    receive(context, |done| library.delete_playlist(context, &owned, done)).unwrap();
    sql("DELETE FROM playlists WHERE name='Rust scope fixture' AND source_id=7;");
}

// Real SDK round trip exercises callback lifetimes, scoped IDs and versioned
// writes. A fixed copy must survive changes to its originating smart playlist.
fn smart_playlists(context: &Context, library: &Library, files: &SourceId) {
    use musikcore::predicates::*;
    let schema = receive(context, |done| {
        library.track_predicate_query_schema(context, PredicateScope::Source(files), done)
    })
    .unwrap();
    assert!(schema.tests_for("tag:absent").any(|t| t.operand == Operand::Text));
    assert!(schema.tests_for("rating").any(|t| t.comparison == Comparison::AtLeast));
    let query = TrackPredicateQuery {
        predicate: Predicate::All(vec![
            Predicate::Any(vec![
                Predicate::Test {
                    field: "rating".into(),
                    comparison: Comparison::AtLeast,
                    value: Value::Number(0),
                },
                Predicate::Test {
                    field: "title".into(),
                    comparison: Comparison::Contains,
                    value: Value::Text("Été".into()),
                },
            ]),
            Predicate::Not(Box::new(Predicate::Test {
                field: "tag:absent".into(),
                comparison: Comparison::Equal,
                value: Value::Text("mood".into()),
            })),
        ]),
        order: Sort::Title,
        max_tracks: Some(1),
    };
    let snapshot = receive(context, |done| {
        library.open_track_predicate_query(context, PredicateScope::Global, &query, done)
    })
    .unwrap();
    assert_eq!(snapshot.len(), 1);
    let draft = SmartPlaylist {
        name: "Smart É".into(),
        source: None,
        query,
    };
    let id = receive(context, |done| library.create_smart_playlist(context, &draft, done)).unwrap();
    let mut saved =
        receive(context, |done| library.smart_playlist_definition(context, &id, done)).unwrap();
    assert_eq!(saved.playlist, draft);
    assert_eq!(saved.id(), &id);
    assert_eq!(saved.revision(), 1);
    let opened = receive(context, |done| library.playlist(context, &id, done)).unwrap();
    let copy = receive(context, |done| {
        library.create_playlist_from_tracks(context, "Fixed", &opened, done)
    })
    .unwrap();
    saved.playlist.name = "Changed".into();
    saved.playlist.source = Some(files.clone());
    saved.playlist.query.predicate = Predicate::Not(Box::new(Predicate::MatchAll));
    assert_eq!(
        receive(context, |done| library.update_smart_playlist(context, &saved, done)).unwrap(),
        id
    );
    assert_eq!(
        receive(context, |done| library.update_smart_playlist(context, &saved, done))
            .unwrap_err()
            .kind,
        ErrorKind::StaleSnapshot
    );
    let entries = receive(context, |done| library.playlists(context, done)).unwrap();
    assert!(
        entries.iter().any(|p| p.id == id
            && p.kind == PlaylistKind::Smart
            && p.source.as_ref() == Some(files))
    );
    assert!(entries.iter().any(|p| p.id == copy && p.kind == PlaylistKind::Manual));
    assert!(receive(context, |done| library.playlist(context, &id, done)).unwrap().is_empty());
    assert_eq!(receive(context, |done| library.playlist(context, &copy, done)).unwrap().len(), 1);
    for target in [id, copy] {
        receive(context, |done| library.delete_playlist(context, &target, done)).unwrap();
    }
}
