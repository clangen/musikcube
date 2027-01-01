/* one process exercises the SDK adapter against real tagged audio. the launcher
sets an isolated profile before runtime creation; the user's library is untouched. */
use crate::{
    libraries::LOCAL,
    library::Library,
    model::{Choice, Page},
    musikcore::{Result, Wake},
    settings::Output,
};
use eframe::egui;
use std::{
    path::Path,
    time::{Duration, Instant},
};

/* bounded dispatch waits prove async completion without relying on fixed sleeps. */
fn until(
    c: &mut Library,
    ui: &egui::Context,
    label: &str,
    predicate: impl Fn(&Library) -> bool,
) -> Result<()> {
    let deadline = Instant::now() + Duration::from_secs(25);
    while Instant::now() < deadline {
        c.dispatch(ui)?;
        if predicate(c) {
            return Ok(());
        }
        if let Some(error) = c.notice.as_ref().filter(|n| n.error) {
            return Err(format!("{label}: {}", error.text));
        }
        std::thread::park_timeout(Duration::from_millis(5));
    }
    c.update_player();
    Err(format!(
        "Timed out: {label} ({} rows; state {:?}; stream {:?}; track {})",
        c.count(),
        c.playback_state.transport_state,
        c.playback_state.stream,
        c.playing.id
    ))
}
/* cover collection, playlist and playback contracts through the actual installed runtime. */
pub fn run(plugins: &Path, fixture: &Path) -> Result<()> {
    if std::env::var_os("XDG_CONFIG_HOME").is_none() {
        return Err("Set an isolated XDG_CONFIG_HOME for integration checks.".into());
    }
    let ui = egui::Context::default();
    let runtime =
        crate::musikcore::Runtime::library(plugins, Wake::Thread(std::thread::current()))?;
    let playback = std::rc::Rc::new(std::cell::RefCell::new(
        runtime.core().playback().map_err(|e| e.to_string())?,
    ));
    let mut c = Library::new(runtime, &playback)?;
    until(&mut c, &ui, "initial query", |c| !c.browse.searching)?;
    let directory = fixture.to_str().ok_or("Invalid fixture path")?.to_owned();
    let mut draft = c.settings().clone();
    c.apply_local_settings(&mut draft, &mut [(LOCAL, vec![directory])].into())?;
    until(&mut c, &ui, "index fixture", |c| {
        c.local_state(LOCAL) == Some(::musikcore::IndexerState::Idle)
            && c.scan_updates(LOCAL).is_none()
            && c.count() == 72
            && !c.browse.searching
    })?;
    println!("ok: indexer publishes 72 tagged tracks");

    /* replacing queries rapidly must never accept a superseded callback. */
    for text in ["Artist 001", "does not exist", "Artist 002"] {
        c.browse.filter = text.into();
        c.refresh()?;
    }
    until(&mut c, &ui, "latest search", |c| {
        !c.browse.searching && c.count() == 24 && c.browse.categories[1].choices.len() == 1
    })?;
    assert_eq!(c.browse.categories[1].choices[&0].name, "Artist 002");
    c.viewport(0..20, &ui);
    until(&mut c, &ui, "page metadata", |c| c.row(0).is_some())?;
    assert!(c.row(0).unwrap().title.contains("Artist 002"));
    println!("ok: superseded search results and categories are discarded");

    /* a geometry-only viewport change must leave overlapping rows available. */
    let title = c.row(0).unwrap().title.clone();
    c.viewport(0..12, &ui);
    assert_eq!(c.row(0).unwrap().title, title);
    c.viewport(0..24, &ui);
    assert_eq!(c.row(0).unwrap().title, title);
    println!("ok: metadata remains visible across viewport resizing");

    c.browse.filter.clear();
    c.refresh()?;
    until(&mut c, &ui, "all genres", |c| {
        !c.browse.searching && c.browse.categories[0].choices.len() == 3
    })?;
    let electronic =
        c.browse.categories[0].choices.values().find(|v| v.name == "Electronic").unwrap().clone();
    c.browse.categories[0].selected = vec![electronic];
    c.refresh()?;
    until(&mut c, &ui, "contextual categories", |c| {
        !c.browse.searching && c.count() == 24 && c.browse.categories[1].choices.len() == 1
    })?;
    assert_eq!(c.browse.categories[1].choices[&0].name, "Artist 002");
    let selected: Choice = c.browse.categories[1].choices[&0].clone();
    c.browse.categories[1].selected = vec![selected.clone()];
    c.browse.filter = "no matches".into();
    c.refresh()?;
    until(&mut c, &ui, "empty category query", |c| !c.browse.searching && c.count() == 0)?;
    assert!(c.browse.categories[1].position(selected.id).is_some());
    println!("ok: contextual categories preserve selections across empty searches");

    c.browse.filter.clear();
    c.browse.categories = Default::default();
    c.refresh()?;
    until(&mut c, &ui, "restore library", |c| !c.browse.searching && c.count() == 72)?;
    crate::library::adapter_checks::run(&mut c, &ui)?;
    let ids = c.ids()[..3].to_vec();
    c.create_playlist(None, "Integration playlist", &[ids[0], ids[1], ids[0], ids[2]], "Created.")?;
    until(&mut c, &ui, "create playlist", |c| {
        !c.writing() && c.browse.playlists.iter().any(|p| p.name == "Integration playlist")
    })?;
    let playlist =
        c.browse.playlists.iter().find(|p| p.name == "Integration playlist").unwrap().id.as_raw();
    c.navigate(Page::Playlist(playlist))?;
    until(&mut c, &ui, "open playlist", |c| !c.browse.searching && c.count() == 4)?;
    assert_eq!(c.ids(), [ids[0], ids[1], ids[0], ids[2]]);
    c.reorder(2, 3)?;
    if c.rename(playlist, "Must not overwrite pending edit").is_ok() {
        return Err("Concurrent playlist mutation was accepted.".into());
    }

    until(&mut c, &ui, "reorder duplicate", |c| {
        !c.writing() && !c.browse.searching && c.ids() == [ids[0], ids[1], ids[2], ids[0]]
    })?;
    assert!(!c.notice.as_ref().is_some_and(|n| n.text == "Playlist updated."));
    c.rename(playlist, "Renamed playlist")?;
    until(&mut c, &ui, "rename playlist", |c| c.playlist_name(playlist) == "Renamed playlist")?;
    assert!(!c.browse.searching, "renaming a playlist restarted its track query");
    c.append(playlist, ids[1])?;
    until(&mut c, &ui, "append playlist", |c| {
        !c.writing() && !c.browse.searching && c.count() == 5
    })?;
    c.remove(1)?;
    until(&mut c, &ui, "remove playlist row", |c| {
        !c.writing() && !c.browse.searching && c.count() == 4
    })?;
    println!("ok: playlist create/rename/append/remove and duplicate-aware reorder");

    let output = Output::read(c.core())?;
    let null = output
        .drivers
        .iter()
        .find(|d| d.to_lowercase().contains("null"))
        .ok_or("Null output missing")?;
    c.core().output().select_driver(null).map_err(|e| e.to_string())?;
    c.core().output().reload().map_err(|e| e.to_string())?;
    c.play(0, c.ids()[0])?;
    until(&mut c, &ui, "start playback", |c| {
        c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Playing
    })?;
    c.navigate(Page::Queue)?;
    assert_eq!(c.count(), 4);
    let before = c.ids().to_vec();
    c.reorder(0, 3)?;
    assert_eq!(c.ids(), [before[1], before[2], before[3], before[0]]);
    playback
        .borrow_mut()
        .control(::musikcore::PlaybackCommand::TogglePause)
        .map_err(|e| e.to_string())?;
    until(&mut c, &ui, "pause playback", |c| {
        c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Paused
    })?;
    c.play(1, c.ids()[1])?;
    until(&mut c, &ui, "play exact queue row", |c| {
        c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Playing
    })?;
    crate::library::adapter_checks::source_scopes(&mut c, &ui)?;
    playback.borrow_mut().control(::musikcore::PlaybackCommand::Stop).map_err(|e| e.to_string())?;
    c.delete(playlist)?;
    until(&mut c, &ui, "delete playlist", |c| {
        !c.writing() && !c.browse.playlists.iter().any(|p| p.id.as_raw() == playlist)
    })?;
    println!("ok: real decoder playback, queue reorder, pause, exact-row playback and stop");

    /* leave the following UI process with its original local settings. */
    let saved = c.settings().clone();
    crate::loopback_checks::run(&mut c, &ui, &playback)?;
    check_offline_library(&mut c)?;
    c.apply_settings(saved, false)?;

    /* shutdown with live requests must cancel safely while callback storage lives. */
    c.navigate(Page::Library)?;
    c.browse.filter = "Artist 003".into();
    c.refresh()?;
    drop(playback);
    drop(c);
    println!("ok: shutdown while queries are pending");
    Ok(())
}

fn check_offline_library(c: &mut Library) -> Result<()> {
    use ::musikcore::{LibraryAccess, SavedLocalLibrary};

    let mut settings = c.settings().clone();
    let id = crate::libraries::next_id(&settings);
    let directory = Path::new(&std::env::var_os("XDG_CONFIG_HOME").unwrap()).join("removable");
    let entry = SavedLocalLibrary {
        id,
        name: "Removable".into(),
        directory: directory.to_str().ok_or("Invalid fixture path")?.into(),
        options: Default::default(),
    };
    settings.locals.push(entry.clone());
    settings.tabs = vec![id];
    settings.selected = id;
    c.apply_settings(settings.clone(), true)?;
    assert!(c.offline_reason(id).is_some());
    assert!(!directory.exists());

    /* make the database available after launch. retry must bind the returned
    library even when the default tab is hidden. */
    let returned = ::musikcore::Library::open_local(c.core(), &directory, LibraryAccess::ReadWrite)
        .map_err(|e| e.to_string())?;
    c.reconnect(id)?;
    assert!(c.ready(id) && returned.same_library(c.library()));
    assert!(c.local_paths(id)?.is_empty());

    let duplicate = crate::libraries::next_id(&settings);
    #[cfg(unix)]
    let entry = {
        let alias = directory.with_file_name("alias");
        std::os::unix::fs::symlink(&directory, &alias).map_err(|e| e.to_string())?;
        SavedLocalLibrary {
            directory: alias.to_str().unwrap().into(),
            ..entry
        }
    };
    settings.locals.push(SavedLocalLibrary {
        id: duplicate + 1,
        name: "New".into(),
        directory: String::new(),
        options: Default::default(),
    });
    settings.locals.push(SavedLocalLibrary {
        id: duplicate,
        name: "Duplicate".into(),
        ..entry
    });
    let root = c.core().path(::musikcore::PathKind::Data).unwrap().join("libraries");
    let count = || std::fs::read_dir(&root).map_or(0, |dirs| dirs.count());
    let before = count();
    for _ in 0..2 {
        assert!(c.apply_local_settings(&mut settings, &mut Default::default()).is_err());
        assert_eq!(count(), before, "a rejected import created a database");
    }
    assert!(c.settings().local(duplicate).is_none());
    assert!(returned.same_library(c.library()));
    println!("ok: an offline library retries without creating a database or accepting duplicates");
    Ok(())
}

#[cfg(unix)]
pub fn daemon(plugins: &Path, enable: bool) -> Result<()> {
    if std::env::var_os("MUSIKCUBED_LOCKFILE_OVERRIDE").is_none() {
        return Err("Set an isolated daemon lock file for integration checks.".into());
    }
    let ui = egui::Context::default();
    let runtime =
        crate::musikcore::Runtime::library(plugins, Wake::Thread(std::thread::current()))?;
    let playback = std::rc::Rc::new(std::cell::RefCell::new(
        runtime.core().playback().map_err(|e| e.to_string())?,
    ));
    let mut library = Library::new(runtime, &playback)?;
    assert_eq!(library.daemon_mode(), !enable);
    if enable {
        library.set_daemon_mode(true)?;
    }
    loop {
        library.dispatch(&ui)?;
        if let Some(error) = library.offline_reason(LOCAL) {
            return Err(error.to_owned());
        }
        if library.using_remote() && library.playback_ready() {
            break;
        }
        std::thread::park();
    }
    assert!(playback.borrow().status().unwrap().remote);
    assert_eq!(library.settings().tabs, [LOCAL]);
    if !enable {
        library.set_daemon_mode(false)?;
        assert!(!library.using_remote());
        assert!(!playback.borrow().status().unwrap().remote);
    }
    Ok(())
}
