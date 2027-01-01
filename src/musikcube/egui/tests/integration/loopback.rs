/* a disposable server runs against tagged silence. this covers remote
categories and streamed playback without accessing the user's server or credentials. */
use crate::{
    libraries::{Encoder, LOCAL, Server, Streaming},
    library::Library,
    model::Page,
    musikcore::Result,
};
use ::musikcore::LibrarySettings;
use eframe::egui;
use std::{
    net::TcpListener,
    time::{Duration, Instant},
};
/* request dispatch and viewport paging continue until the named boundary settles. */
fn until(
    c: &mut Library,
    ui: &egui::Context,
    label: &str,
    predicate: impl Fn(&Library) -> bool,
) -> Result<()> {
    let deadline = Instant::now() + Duration::from_secs(20);
    while Instant::now() < deadline {
        c.dispatch(ui)?;
        if c.count() > 0 {
            c.viewport(0..c.count().min(12), ui);
        }
        if let Some(notice) = c.notice.as_ref().filter(|n| n.error) {
            return Err(format!("{label}: {}", notice.text));
        }
        if predicate(c) {
            return Ok(());
        }
        std::thread::park_timeout(Duration::from_millis(5));
    }
    Err(format!(
        "Timed out: {label}; artwork={:?}, playing={:?}, album={:?}",
        c.artwork_check_state(),
        c.playing.id,
        c.playing.album
    ))
}

fn receive<T: 'static>(
    context: &::musikcore::Context,
    submit: impl FnOnce(
        Box<dyn FnOnce(::musikcore::Result<T>)>,
    ) -> ::musikcore::Result<::musikcore::Request>,
) -> Result<T> {
    let result = std::rc::Rc::new(std::cell::Cell::new(None));
    let saved = result.clone();
    let request =
        submit(Box::new(move |value| saved.set(Some(value)))).map_err(|e| e.to_string())?;
    context.wait(&request).map_err(|e| e.to_string())?;
    result.take().ok_or("No completion")?.map_err(|e| e.to_string())
}

/* use a second session to bypass the foreground tab's write completion handler.
only a change delivered by the server can refresh its sidebar and open list. */
fn playlist_changes(
    c: &mut Library,
    ui: &egui::Context,
    writer: &::musikcore::Library,
) -> Result<()> {
    use ::musikcore::predicates::{Predicate, SmartPlaylist, TrackPredicateQuery};

    let first = c.ids()[0];
    let track = writer.track_id_from_raw(first).map_err(|e| e.to_string())?;
    let playlist = receive(c.core(), |done| {
        writer.create_playlist(c.core(), "Shared playlist", &[track], done)
    })?
    .ok_or("Missing playlist ID")?;
    let id = playlist.as_raw();
    until(c, ui, "remote playlist creation", |c| c.playlist_name(id) == "Shared playlist")?;
    c.navigate(Page::Playlist(id))?;
    until(c, ui, "open shared playlist", |c| !c.browse.searching && c.ids() == [first])?;

    receive(c.core(), |done| writer.rename_playlist(c.core(), &playlist, "New name", done))?;
    until(c, ui, "remote playlist rename", |c| c.playlist_name(id) == "New name")?;
    assert_eq!(c.browse.page, Page::Playlist(id));
    assert_eq!(c.ids(), [first]);

    let duplicate = writer.track_id_from_raw(first).map_err(|e| e.to_string())?;
    receive(c.core(), |done| writer.append_playlist(c.core(), &playlist, &[duplicate], done))?;
    until(c, ui, "remote playlist append", |c| !c.browse.searching && c.ids() == [first, first])?;

    let draft = SmartPlaylist {
        name: "Two tracks".into(),
        source: None,
        query: TrackPredicateQuery {
            predicate: Predicate::MatchAll,
            order: ::musikcore::Sort::Title,
            max_tracks: Some(2),
        },
    };
    let smart = receive(c.core(), |done| writer.create_smart_playlist(c.core(), &draft, done))?;
    until(c, ui, "smart playlist created", |c| c.playlist_name(smart.as_raw()) == "Two tracks")?;
    // "Two tracks" precedes "New name" even though the manual playlist
    // sorts first by name. Moving its row must preserve the open selection.
    let names: Vec<_> = c
        .browse
        .playlists
        .iter()
        .filter(|p| p.id.as_raw() == smart.as_raw() || p.id.as_raw() == id)
        .map(|p| p.name.as_str())
        .collect();
    assert_eq!(names, ["Two tracks", "New name"]);
    assert_eq!(c.browse.page, Page::Playlist(id));

    receive(c.core(), |done| writer.delete_playlist(c.core(), &playlist, done))?;
    until(c, ui, "remote playlist deletion", |c| {
        c.browse.page == Page::Library
            && !c.browse.searching
            && c.count() == 72
            && !c.browse.playlists.iter().any(|p| p.id.as_raw() == id)
    })?;

    let id = smart.as_raw();
    c.navigate(Page::Playlist(id))?;
    until(c, ui, "open smart playlist", |c| !c.browse.searching && c.count() == 2)?;
    let mut saved =
        receive(c.core(), |done| writer.smart_playlist_definition(c.core(), &smart, done))?;
    saved.playlist.name = "One track".into();
    saved.playlist.query.max_tracks = Some(1);
    receive(c.core(), |done| writer.update_smart_playlist(c.core(), &saved, done))?;
    until(c, ui, "combined name and rule edit", |c| {
        c.playlist_name(id) == "One track" && !c.browse.searching && c.count() == 1
    })?;
    receive(c.core(), |done| writer.delete_playlist(c.core(), &smart, done))?;
    until(c, ui, "deleted smart playlist", |c| {
        c.browse.page == Page::Library && !c.browse.searching && c.count() == 72
    })?;
    assert_eq!(c.settings().selected, 1);
    println!("ok: a second session creates, renames, edits and deletes manual and smart playlists");
    Ok(())
}

/* keep both ephemeral reservations alive until their distinct port numbers are
known, then hand the ports to the actual server plugin. */
pub fn run(
    c: &mut Library,
    ui: &egui::Context,
    playback: &std::cell::RefCell<::musikcore::Playback>,
) -> Result<()> {
    let metadata = TcpListener::bind(("127.0.0.1", 0)).map_err(|e| e.to_string())?;
    let audio = TcpListener::bind(("127.0.0.1", 0)).map_err(|e| e.to_string())?;
    let metadata_port = metadata.local_addr().map_err(|e| e.to_string())?.port();
    let audio_port = audio.local_addr().map_err(|e| e.to_string())?.port();
    drop((metadata, audio));
    let password = format!("fixture-{}-{}", std::process::id(), metadata_port);
    const SERVER_ID: &str = "9fc897a3-dfd5-4524-a0fc-b02f46aea4a9";
    use ::musikcore::SettingValue::{Boolean, Integer, Text};
    {
        let mut plugins = c.core().plugins();
        for (key, value) in [
            ("websocket_server_enabled", Boolean(true)),
            ("http_server_enabled", Boolean(true)),
            ("use_ipv6", Boolean(false)),
            ("transcoder_synchronous", Boolean(false)),
            ("websocket_server_port", Integer(i32::from(metadata_port))),
            ("http_server_port", Integer(i32::from(audio_port))),
            ("transcoder_cache_count", Integer(0)),
            ("transcoder_max_active_count", Integer(4)),
            ("password", Text(password.clone())),
        ] {
            plugins.write_setting(SERVER_ID, key, value).map_err(|e| e.to_string())?;
        }
        plugins.apply_settings(SERVER_ID).map_err(|e| e.to_string())?;
    }
    let result = (|| {
        c.browse.filter.clear();
        c.browse.categories = Default::default();
        let first = Server {
            host: "127.0.0.1".into(),
            password: password.clone(),
            metadata_port,
            audio_port,
            name: "Studio".into(),
            streaming: Streaming::Always,
            encoder: Encoder::Flac,
            ..Default::default()
        };
        let second = Server {
            id: 2,
            name: "Kitchen".into(),
            streaming: Streaming::Unrecognized,
            ..first.clone()
        };
        let settings = LibrarySettings {
            servers: vec![first, second],
            tabs: vec![2, LOCAL, 1],
            selected: 1,
            ..Default::default()
        };
        let mut rejected = settings.clone();
        rejected.servers[0].password.clear();
        c.apply_settings(rejected, true)?;
        until(c, ui, "password rejected", |c| c.offline_reason(1).is_some())?;
        assert!(c.offline_reason(1).unwrap().contains("password"));
        c.apply_settings(settings, true)?;
        /* let the initial library reads finish before stopping the server.
        otherwise their errors can arrive before the disconnect event. */
        until(c, ui, "both tabs connected and library loaded", |c| {
            c.ready(1) && c.ready(2) && c.count() == 72 && c.requests_idle()
        })?;
        assert_eq!(c.settings().selected, 1);
        let set_listeners = |c: &Library, enabled| -> Result<()> {
            let mut plugins = c.core().plugins();
            plugins
                .write_settings(
                    SERVER_ID,
                    &[
                        ("websocket_server_enabled", Boolean(enabled)),
                        ("http_server_enabled", Boolean(enabled)),
                    ],
                )
                .map_err(|e| e.to_string())?;
            plugins.apply_settings(SERVER_ID).map_err(|e| e.to_string())
        };
        set_listeners(c, false)?;
        until(c, ui, "both tabs stay open offline", |c| {
            c.offline_reason(1).is_some() && c.offline_reason(2).is_some()
        })?;
        assert_eq!(c.settings().tabs, [2, LOCAL, 1]);
        assert_eq!(c.settings().selected, 1);
        set_listeners(c, true)?;
        until(c, ui, "tabs recover automatically", |c| {
            c.ready(1) && c.ready(2) && c.using_remote()
        })?;
        assert_eq!(c.settings().selected, 1);
        let mut edited = c.settings().clone();
        edited.servers[1].streaming = Streaming::Always;
        edited.servers[1].encoder = Encoder::Opus;
        let revision = c.source_revision();
        c.apply_settings(edited, false)?;
        until(c, ui, "background transcode options reconnect", |c| c.ready(2))?;
        assert_eq!(c.source_revision(), revision);
        assert_eq!(c.settings().selected, 1);
        c.select_tab(2)?;
        let writer = c.core().library().map_err(|e| e.to_string())?;
        c.select_tab(1)?;
        println!(
            "ok: both sessions reconnect after a server restart and background edits keep focus"
        );
        until(c, ui, "fixture remote library", |c| {
            c.using_remote() && !c.browse.searching && c.count() == 72 && !c.categories_loading()
        })?;
        until(c, ui, "initial remote reads", |c| c.requests_idle())?;
        playlist_changes(c, ui, &writer)?;
        until(c, ui, "remote sources", |c| !c.browse.sources_loading)?;
        let files = c
            .browse
            .sources
            .iter()
            .find(|source| source.id.as_raw() == 0)
            .ok_or("Remote Files source missing")?
            .id
            .clone();
        c.select_library_source(Some(files))?;
        until(c, ui, "remote source filter", |c| {
            !c.browse.searching && c.count() == 72 && !c.categories_loading()
        })?;
        /* the second connection creates a playlist outside the visible track scope. */
        let sources = receive(c.core(), |done| writer.sources(c.core(), done))?;
        let other =
            sources.into_iter().find(|s| s.id.as_raw() != 0).ok_or("Remote source missing")?;
        let playlist = receive(c.core(), |done| {
            writer.create_source_playlist(c.core(), &other.id, "Remote branch", &[], done)
        })?
        .ok_or("Missing remote branch playlist")?;
        let id = playlist.as_raw();
        until(c, ui, "unfiltered remote branches", |c| c.playlist_name(id) == "Remote branch")?;
        c.browse.expanded.insert(other.id.as_raw());
        c.browse.nested_playlist = true;
        c.navigate(Page::Playlist(id))?;
        until(c, ui, "open playlist from another source", |c| {
            !c.browse.searching && c.count() == 0
        })?;
        c.rename(id, "Inactive rename")?;
        c.select_tab(LOCAL)?;
        until(c, ui, "finish background rename", |c| c.requests_idle())?;
        assert!(c.browse.expanded.is_empty());
        assert!(!c.browse.nested_playlist);
        c.select_tab(1)?;
        until(c, ui, "restore selected branch", |c| {
            c.requests_idle() && c.playlist_name(id) == "Inactive rename"
        })?;
        assert!(c.browse.expanded.contains(&other.id.as_raw()));
        assert!(c.browse.nested_playlist);
        assert_eq!(c.browse.page, Page::Playlist(id));
        receive(c.core(), |done| writer.delete_playlist(c.core(), &playlist, done))?;
        until(c, ui, "remove remote branch", |c| {
            c.browse.page == Page::Library && c.count() == 72 && c.requests_idle()
        })?;
        drop(writer);
        c.browse.categories[0].selected = vec![
            c.browse.categories[0]
                .choices
                .values()
                .find(|v| v.name == "Electronic")
                .ok_or("Fixture genre missing")?
                .clone(),
        ];
        c.refresh()?;
        until(c, ui, "fixture remote genre", |c| {
            !c.browse.searching && c.count() == 24 && !c.categories_loading()
        })?;
        if c.browse.categories[1].choices.len() != 1
            || c.browse.categories[1].choices[&0].name != "Artist 002"
        {
            return Err("Remote contextual categories did not narrow with genre.".into());
        }
        c.browse.filter = "Track 01".into();
        c.refresh()?;
        until(c, ui, "fixture remote text and genre categories", |c| {
            !c.browse.searching && c.count() == 3 && !c.categories_loading()
        })?;
        if c.browse.categories[1].choices.len() != 1 || c.browse.categories[2].choices.len() != 3 {
            return Err("Remote contextual categories lost their IDs during text filtering.".into());
        }
        c.browse.filter.clear();
        c.refresh()?;
        until(c, ui, "restore fixture remote genre", |c| {
            !c.browse.searching && c.count() == 24 && !c.categories_loading()
        })?;
        until(c, ui, "fixture remote page", |c| {
            (0..c.count()).any(|i| c.row(i).is_some_and(|row| row.album.ends_with("Album 01")))
                && (0..c.count())
                    .any(|i| c.row(i).is_some_and(|row| row.album.ends_with("Album 02")))
        })?;
        let first_album = (0..c.count())
            .find(|&i| c.row(i).is_some_and(|row| row.album.ends_with("Album 01")))
            .ok_or("Fixture album 01 missing")?;
        let next_album = (0..c.count())
            .find(|&i| c.row(i).is_some_and(|row| row.album.ends_with("Album 02")))
            .ok_or("Fixture album 02 missing")?;
        c.play(first_album, c.ids()[first_album])?;
        until(c, ui, "fixture streamed playback", |c| {
            c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Playing
        })?;
        /* exercise remote artwork through the real thumbnail service, then leave
        the album and return to prove the source-scoped disk entry is reused. */
        until(c, ui, "fixture remote artwork", |c| c.artwork.texture.is_some())?;
        c.play(next_album, c.ids()[next_album])?;
        until(c, ui, "fixture next album artwork", |c| {
            c.playing.album.ends_with("Album 02") && c.artwork.texture.is_some()
        })?;
        c.play(first_album, c.ids()[first_album])?;
        until(c, ui, "fixture cached remote artwork", |c| {
            c.playing.album.ends_with("Album 01")
                && c.artwork.texture.is_some()
                && c.artwork_check_state().2
        })?;
        /* the server exposes the same database as the local tab. numeric IDs and
        UUIDs match, but playback must keep using the authenticated connection. */
        let origin = playback
            .borrow()
            .current_track()
            .and_then(|track| track.library())
            .map_err(|error| error.to_string())?;
        c.select_tab(LOCAL)?;
        assert!(!c.playing_in_view());
        c.navigate(crate::model::Page::Queue)?;
        let selection = [0, 0];
        let shared_id = c.ids()[0];
        assert!(c.playlist_selection(&selection).is_err());
        c.play_rows(&selection)?;
        let queue = playback.borrow().queue().map_err(|error| error.to_string())?;
        let replayed = queue
            .tracks()
            .and_then(|tracks| tracks.track(0))
            .and_then(|track| track.library())
            .map_err(|error| error.to_string())?;
        assert!(origin.same_library(&replayed));
        assert!(c.play_rows(&selection).is_err());
        println!("ok: multi-row playback preserves the queue origin and rejects stale selections");
        playback
            .borrow_mut()
            .control(::musikcore::PlaybackCommand::Stop)
            .map_err(|e| e.to_string())?;
        c.select_tab(1)?;
        assert_eq!(c.browse.page, Page::Queue);
        c.navigate(Page::Library)?;
        until(c, ui, "stop fixture stream", |c| {
            c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Stopped
        })?;
        c.select_tab(LOCAL)?;
        assert!(c.ready(1), "browsing Local keeps the remote available");
        until(c, ui, "restore fixture local", |c| {
            !c.using_remote() && !c.browse.searching && c.count() == 72
        })?;
        assert!(c.browse.source.is_none());
        let local_row =
            c.ids().iter().position(|&id| id == shared_id).ok_or("Missing shared ID")?;
        c.queue_rows(&[local_row], ::musikcore::InsertPosition::Append)?;
        c.navigate(crate::model::Page::Queue)?;
        let mixed = playback.borrow().queue().map_err(|e| e.to_string())?;
        assert_eq!(mixed.len(), 3);
        assert!(mixed.ids().is_empty());
        assert!(c.playlist_selection(&[0, 2]).is_err());
        assert!(c.playlist_selection(&[2]).is_ok());
        assert_eq!(c.ids(), &[shared_id; 3]);
        until(c, ui, "mixed origins before reorder", |c| {
            c.row(2).is_some_and(|row| row.library_name.as_deref() == Some("Local"))
                && c.row(1)
                    .is_some_and(|row| row.library_name.as_deref() == Some(c.settings().title(1)))
        })?;
        // The ID vector and first origin stay unchanged across this reorder.
        c.reorder_rows(&[2], 1)?;
        assert_eq!(c.ids(), &[shared_id; 3]);
        assert!(c.playlist_selection(&[1]).is_ok());
        assert!(c.playlist_selection(&[2]).is_err());
        until(c, ui, "mixed queue metadata", |c| {
            c.row(1).is_some_and(|row| row.library_name.as_deref() == Some("Local"))
                && c.row(2)
                    .is_some_and(|row| row.library_name.as_deref() == Some(c.settings().title(1)))
        })?;
        c.disconnect(1)?;
        assert!(c.settings().tabs.contains(&1) && !c.ready(1));
        c.apply_settings(c.settings().clone(), false)?;
        c.reconnect(1)?;
        until(c, ui, "background reconnect", |c| c.ready(1))?;
        assert_eq!(c.settings().selected, LOCAL);
        c.select_tab(1)?;
        assert!(origin.same_library(c.library()), "reconnecting must reuse the session");
        c.disconnect(1)?;
        assert_eq!(c.settings().selected, 1);
        c.select_tab(LOCAL)?;
        c.select_tab(1)?;
        assert!(c.offline_reason(1).is_some(), "manual disconnect survives selection");
        c.reconnect(1)?;
        until(c, ui, "active tab reconnect", |c| c.ready(1) && c.using_remote())?;
        c.close_tab(1)?;
        assert!(!c.ready(1) && !c.settings().tabs.contains(&1));
        assert_eq!(c.settings().selected, LOCAL);
        assert_eq!(c.browse.page, Page::Queue);
        until(c, ui, "disconnected remote rows remain visible", |c| {
            c.row(0).is_some_and(|row| row.unavailable)
                && c.row(1).is_some_and(|row| !row.unavailable)
                && c.row(2).is_some_and(|row| row.unavailable)
        })?;
        assert!(c.queue_library(0).1);
        assert!(!c.queue_library(1).1);
        c.report("Keep this status", false, false);
        let result = c.play(0, c.ids()[0]);
        c.playback_action(result);
        assert_eq!(c.notice.as_ref().unwrap().text, "Keep this status");
        assert!(c.activity.messages().any(
            |message| message == "Could not play the selected track because it is unavailable."
        ));
        let old_queue = c.queue()?;
        c.remove_rows(&[0, 2])?;
        until(c, ui, "remove only offline occurrences", |c| {
            c.count() == 1
                && c.row(0).is_some_and(|row| row.library_name.as_deref() == Some("Local"))
        })?;
        assert!(c.clear_queue(&old_queue).is_err());
        c.clear_queue(&c.queue()?)?;
        until(c, ui, "clear queue", |c| c.count() == 0)?;
        c.navigate(Page::Library)?;
        println!(
            "ok: mixed queue selection, same-ID reorder, unavailable rows, removal and remote tab lifetime"
        );
        assert!(c.ready(2));
        c.close_tab(2)?;
        let local = Server {
            connect_local: true,
            control_playback_on_server: true,
            ..Default::default()
        };
        c.apply_settings(
            LibrarySettings {
                servers: vec![local],
                tabs: vec![LOCAL, 1],
                selected: 1,
                ..Default::default()
            },
            true,
        )?;
        until(c, ui, "browse the embedded server", |c| {
            c.using_remote() && !c.browse.searching && c.count() == 72 && c.row(0).is_some()
        })?;
        let track = c.ids()[0];
        c.play(0, track)?;
        until(c, ui, "embedded server plays the requested track", |c| {
            c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Playing
                && c.playing.id == track
        })?;
        playback
            .borrow_mut()
            .control(::musikcore::PlaybackCommand::Stop)
            .map_err(|e| e.to_string())?;
        until(c, ui, "embedded server stops playback", |c| {
            c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Stopped
        })?;
        c.navigate(Page::Queue)?;
        until(c, ui, "server queue", |c| c.count() == 72 && c.row(0).is_some())?;
        assert!(playback.borrow().status().unwrap().remote);
        c.select_tab(LOCAL)?;
        assert!(!playback.borrow().status().unwrap().remote);
        assert_eq!(c.browse.page, Page::Queue);
        c.select_tab(1)?;
        assert!(playback.borrow().status().unwrap().remote);
        until(c, ui, "return to server queue", |c| c.count() == 72 && c.row(0).is_some())?;
        c.disconnect(1)?;
        assert!(!c.playback_ready());
        c.reconnect(1)?;
        until(c, ui, "restore server playback", |c| {
            c.playback_ready() && c.count() == 72 && c.row(0).is_some()
        })?;
        assert!(playback.borrow().status().unwrap().remote);
        c.close_tab(1)?;
        assert!(!playback.borrow().status().unwrap().remote);
        println!("ok: remote source selection is independent of local scope");
        println!(
            "ok: authenticated loopback metadata, contextual categories, HTTP audio, disk artwork cache and disconnect"
        );
        Ok(())
    })();
    let mut plugins = c.core().plugins();
    plugins
        .write_setting(SERVER_ID, "websocket_server_enabled", Boolean(false))
        .map_err(|e| e.to_string())?;
    plugins
        .write_setting(SERVER_ID, "http_server_enabled", Boolean(false))
        .map_err(|e| e.to_string())?;
    let stopped = plugins.apply_settings(SERVER_ID).map_err(|e| e.to_string());
    result.and(stopped)
}
