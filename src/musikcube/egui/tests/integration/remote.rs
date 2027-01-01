/* read-only checks against the connection explicitly configured in the preview.
settings are loaded through the same path as the app. */
use crate::{
    libraries::LOCAL,
    library::Library,
    musikcore::{Result, Wake},
};
use ::musikcore::LibrarySettings;
use eframe::egui;
use std::{
    path::Path,
    time::{Duration, Instant},
};
/* keep dispatch and visible-range reads moving while the remote responds. */
fn until(
    c: &mut Library,
    ui: &egui::Context,
    label: &str,
    predicate: impl Fn(&Library) -> bool,
) -> Result<()> {
    let start = Instant::now();
    while start.elapsed() < Duration::from_secs(60) {
        c.dispatch(ui)?;
        if c.count() > 0 {
            c.viewport(0..c.count().min(12), ui);
        }
        if let Some(error) = c.notice.as_ref().filter(|n| n.error) {
            return Err(format!("{label}: {}", error.text));
        }
        if predicate(c) {
            println!("ok: {label} ({:.2}s)", start.elapsed().as_secs_f64());
            return Ok(());
        }
        std::thread::park_timeout(Duration::from_millis(5));
    }
    Err(format!("Timed out: {label}"))
}
/* use the saved connection without exposing credentials or modifying remote playlists. */
pub fn run(plugins: &Path) -> Result<()> {
    let (mut settings, _) = LibrarySettings::load().map_err(|e| e.to_string())?;
    let id = settings
        .remote(settings.selected)
        .or(settings.servers.first())
        .ok_or("No saved connections.")?
        .id;
    settings.tabs = vec![LOCAL, id];
    settings.selected = id;
    let ui = egui::Context::default();
    let runtime =
        crate::musikcore::Runtime::library(plugins, Wake::Thread(std::thread::current()))?;
    let playback = std::rc::Rc::new(std::cell::RefCell::new(
        runtime.core().playback().map_err(|e| e.to_string())?,
    ));
    let mut c = Library::new(runtime, &playback)?;
    c.apply_settings(settings, true)?;
    until(&mut c, &ui, "remote connection and library", |c| {
        c.using_remote()
            && !c.browse.searching
            && c.count() > 0
            && c.browse.categories.iter().all(|f| !f.choices.is_empty())
    })?;
    println!(
        "remote collection: {} tracks; categories {}/{}/{}",
        c.count(),
        c.browse.categories[0].choices.len(),
        c.browse.categories[1].choices.len(),
        c.browse.categories[2].choices.len()
    );
    until(&mut c, &ui, "visible remote metadata", |c| c.row(0).is_some())?;
    if std::env::var_os("MUSIKCUBE_TEST_REMOTE_PLAYBACK").is_some() {
        /* Null output exercises HTTPS streaming and cover caching without sound.
        no playlist, rating or tag mutation is submitted to the remote server. */
        let output = crate::settings::Output::read(c.core())?;
        let null = output
            .drivers
            .iter()
            .find(|name| name.to_lowercase().contains("null"))
            .ok_or("Null output missing")?;
        c.core().output().select_driver(null).map_err(|e| e.to_string())?;
        c.core().output().reload().map_err(|e| e.to_string())?;
        c.play(0, c.ids()[0])?;
        until(&mut c, &ui, "remote HTTPS playback", |c| {
            c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Playing
        })?;
        until(&mut c, &ui, "remote artwork request settles", |c| {
            c.artwork.texture.is_some()
                || c.artwork_check_state().0 == 0 && !c.artwork_check_state().1
        })?;
        /* album lookup is asynchronous; give it a bounded opportunity to produce
        a real cover before deciding that this particular track has none. */
        let deadline = Instant::now() + Duration::from_secs(5);
        while c.artwork.texture.is_none() && Instant::now() < deadline {
            c.dispatch(&ui)?;
            std::thread::park_timeout(Duration::from_millis(5));
        }
        let has_cover = c.artwork.texture.is_some();
        playback
            .borrow_mut()
            .control(::musikcore::PlaybackCommand::Stop)
            .map_err(|e| e.to_string())?;
        until(&mut c, &ui, "stop remote playback", |c| {
            c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Stopped
                && c.playing.id == 0
        })?;
        if has_cover {
            c.play(0, c.ids()[0])?;
            until(&mut c, &ui, "remote artwork reused from disk", |c| {
                c.artwork.texture.is_some() && c.artwork_check_state().2
            })?;
            playback
                .borrow_mut()
                .control(::musikcore::PlaybackCommand::Stop)
                .map_err(|e| e.to_string())?;
            until(&mut c, &ui, "stop cache verification stream", |c| {
                c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Stopped
            })?;
        } else {
            println!(
                "note: first remote track has no available cover; disk cache covered separately by unit checks"
            );
        }
    }
    let artist = c.browse.categories[1]
        .choices
        .values()
        .find(|choice| choice.id > 0)
        .cloned()
        .ok_or("No artist to test")?;
    c.browse.categories[1].selected = vec![artist.clone()];
    c.refresh()?;
    until(&mut c, &ui, "artist category and contextual categories", |c| {
        !c.browse.searching
            && c.count() > 0
            && !c.browse.categories[2].choices.is_empty()
            && !c.categories_loading()
    })?;
    assert!(c.row(0).is_none_or(|row| row.artist.eq_ignore_ascii_case(&artist.name)));
    let album = c.browse.categories[2]
        .choices
        .values()
        .find(|choice| choice.id > 0)
        .cloned()
        .ok_or("No album to test")?;
    c.browse.categories[2].selected = vec![album];
    c.refresh()?;
    until(&mut c, &ui, "combined artist/album filter", |c| {
        !c.browse.searching && c.count() > 0 && !c.categories_loading()
    })?;
    c.browse.filter = "musikcube-fixture-no-matches-9f83ab".into();
    c.refresh()?;
    until(&mut c, &ui, "empty search retains selected categories", |c| {
        !c.browse.searching && c.count() == 0 && !c.categories_loading()
    })?;
    assert_eq!(c.browse.categories[1].selected.first().unwrap().id, artist.id);
    assert!(c.browse.categories[1].position(artist.id).is_some());
    c.select_tab(0)?;
    until(&mut c, &ui, "return to local while remote stays reusable", |c| {
        !c.using_remote() && !c.browse.searching
    })?;
    c.browse.filter = artist.name.clone();
    c.select_tab(id)?;
    until(&mut c, &ui, "remote reselect with retained search", |c| {
        c.using_remote() && !c.browse.searching && c.count() > 0 && !c.categories_loading()
    })?;
    c.disconnect(id)?;
    until(&mut c, &ui, "explicit disconnect leaves local usable", |c| {
        !c.using_remote() && !c.browse.searching
    })?;
    println!("ok: remote checks completed without playlist mutations");
    Ok(())
}
