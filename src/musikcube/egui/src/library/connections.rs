use super::*;
use crate::libraries::Server;
use ::musikcore::{LibrarySettings, PlaybackDestination, RemoteSession, RemoteState};

pub(super) struct Remote {
    ticket: u64,
    _subscription: ::musikcore::RemoteSubscription,
    opening: ::musikcore::Request,
    view: Option<::musikcore::Library>,
    session: RemoteSession,
    disconnected_by_user: bool,
    failure: Option<String>,
    pub(super) key: String,
}

impl Remote {
    fn start(owner: &mut Library, server: &Server) -> Result<Self> {
        let endpoint = crate::libraries::endpoint(server, owner.core())?;
        let mut session = RemoteSession::new(endpoint.options()).map_err(|e| e.to_string())?;

        /* a replacement can reuse the server ID while callbacks from the
        old session are still queued. browsing revisions are independent. */
        let id = server.id;
        let ticket = owner.requests.next_ticket();
        let events = owner.requests.inbox.clone();
        let subscription = session
            .register_listener(owner.core(), move |_| {
                events.borrow_mut().push(Event::Remote(id, ticket, None));
            })
            .map_err(|e| e.to_string())?;
        let opening =
            Self::connect(&mut session, owner.core(), owner.requests.inbox.clone(), id, ticket)?;
        Ok(Self {
            ticket,
            _subscription: subscription,
            opening,
            view: None,
            session,
            disconnected_by_user: false,
            failure: None,
            key: format!("remote:{id}:{}:{}", endpoint.identity(), endpoint.allow_untrusted),
        })
    }

    fn connect(
        session: &mut RemoteSession,
        context: &::musikcore::Context,
        events: Inbox,
        id: u64,
        ticket: u64,
    ) -> Result<::musikcore::Request> {
        session
            .connect(context, move |result| {
                let error = result.err().map(|e| e.message);
                events.borrow_mut().push(Event::Remote(id, ticket, error));
            })
            .map_err(|e| e.to_string())
    }

    pub(super) fn view(&self) -> Option<&::musikcore::Library> {
        self.view.as_ref()
    }
}

/* keep sidebar metadata and selection while the tab's track window is inactive. */
#[derive(Default)]
struct Sidebar {
    expanded: HashSet<i32>,
    nested_playlist: bool,
    page: View,
    playlists: Rc<Vec<::musikcore::Playlist>>,
}

/* the daemon and the default local library share a saved ID but have
separate views, source filters and playlist selections. */
#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub(super) enum Tab {
    Local(u64),
    Remote(u64),
}

impl Default for Tab {
    fn default() -> Self {
        Self::Local(LOCAL)
    }
}

#[derive(Default)]
pub(super) struct Connections {
    inactive: HashMap<Tab, Sidebar>,
    pub(super) settings: LibrarySettings,
    pub(super) sessions: HashMap<u64, Result<Remote>>,
    pub(super) bound: Tab,
    pending: Option<u64>,
    dirty: bool,
    revision: u64,
}

fn save_error(error: ::musikcore::Error) -> String {
    if error.kind == ::musikcore::ErrorKind::StaleSnapshot {
        "Library settings changed elsewhere. Restart the app before editing again.".into()
    } else {
        error.to_string()
    }
}

impl Library {
    pub(super) fn load_settings(&mut self) {
        match LibrarySettings::load() {
            Ok((settings, revision)) => {
                self.connections.settings = settings;
                self.connections.revision = revision;
                if self.daemon_mode() && !self.settings().tabs.contains(&LOCAL) {
                    self.connections.settings.set_open(LOCAL, true);
                    self.connections.dirty = true;
                }
            }
            Err(error) => {
                self.report(format!("Could not load library settings. {error}"), true, false)
            }
        }
    }

    pub(super) fn persist(&mut self, settings: &LibrarySettings) -> Result<()> {
        settings.save(&mut self.connections.revision).map_err(save_error)?;
        self.connections.dirty = false;
        Ok(())
    }

    pub fn save_changes(&mut self) {
        if std::mem::take(&mut self.connections.dirty) {
            let result =
                self.connections.settings.save(&mut self.connections.revision).map_err(save_error);
            self.action(result);
        }
    }

    pub fn settings(&self) -> &LibrarySettings {
        &self.connections.settings
    }

    pub fn using_remote(&self) -> bool {
        matches!(self.connections.bound, Tab::Remote(_))
    }

    pub fn remote_loading(&self) -> bool {
        self.using_remote() && self.browse.searching && self.window.tracks.is_none()
    }

    pub fn offline_reason(&self, id: u64) -> Option<&str> {
        if let Some(Err(error)) = self.locals.get(&id) {
            return Some(error);
        }
        match self.connections.sessions.get(&id)? {
            Ok(remote) => remote.failure.as_deref(),
            Err(error) => Some(error),
        }
    }

    pub fn ready(&self, id: u64) -> bool {
        (!self.connections.sessions.contains_key(&id)
            && matches!(self.locals.get(&id), Some(Ok(_))))
            || matches!(self.connections.sessions.get(&id), Some(Ok(remote)) if remote.view.is_some())
    }

    pub fn daemon_mode(&self) -> bool {
        self.connections.sessions.contains_key(&LOCAL)
    }

    #[cfg(unix)]
    pub fn set_daemon_mode(&mut self, enabled: bool) -> Result<()> {
        use crate::daemon;
        if enabled {
            let result = daemon::start(self.core());
            if result.is_err() && !daemon::enabled(self.core())? {
                return result;
            }
            if !self.playback()?.borrow().status().map_err(|e| e.to_string())?.remote {
                self.playback()?
                    .borrow_mut()
                    .control(::musikcore::PlaybackCommand::Stop)
                    .map_err(|e| e.to_string())?;
            }
            /* use the normal connection callbacks without adding an editable
            server to the saved list. a failed restore stays available for retry. */
            let session = result.and_then(|_| {
                Remote::start(
                    self,
                    &Server {
                        id: LOCAL,
                        connect_local: true,
                        control_playback_on_server: true,
                        ..Default::default()
                    },
                )
            });
            self.connections.sessions.insert(LOCAL, session);
        } else {
            let started = matches!(self.connections.sessions.get(&LOCAL), Some(Ok(_)));
            daemon::stop(self.core(), started)?;
            if self.connections.bound != Tab::Local(LOCAL) {
                self.bind_tab(Tab::Local(LOCAL))?;
            }
            self.connections.sessions.remove(&LOCAL);
            self.connections.inactive.remove(&Tab::Remote(LOCAL));
            self.core()
                .plugins()
                .apply_settings(crate::settings::SERVER_ID)
                .map_err(|e| e.to_string())?;
        }
        self.connections.pending = None;
        self.connections.dirty |=
            self.settings().selected != LOCAL || !self.settings().tabs.contains(&LOCAL);
        self.connections.settings.set_open(LOCAL, true);
        self.connections.settings.selected = LOCAL;
        Ok(())
    }

    pub fn move_tab(&mut self, from: usize, to: usize) {
        let tabs = &mut self.connections.settings.tabs;
        if from < tabs.len() && to < tabs.len() {
            let id = tabs.remove(from);
            tabs.insert(to, id);
            self.connections.dirty = true;
        }
    }

    pub fn close_tab(&mut self, id: u64) -> Result<()> {
        let mut settings = self.settings().clone();
        settings.set_open(id, false);
        self.apply_settings(settings, false)
    }

    fn disconnected_by_user(&self, id: u64) -> bool {
        matches!(self.connections.sessions.get(&id), Some(Ok(remote)) if remote.disconnected_by_user)
    }

    pub fn disconnect(&mut self, id: u64) -> Result<()> {
        if id == LOCAL {
            return Ok(());
        }
        if self.connections.bound == Tab::Remote(id) {
            self.bind_tab(Tab::Local(LOCAL))?;
        }
        if self.connections.pending == Some(id) {
            self.connections.pending = None;
        }
        // Keep the session identity so reconnecting can revive queued tracks.
        if let Some(Ok(remote)) = self.connections.sessions.get_mut(&id)
            && !remote.disconnected_by_user
        {
            remote.session.disconnect().map_err(|e| e.to_string())?;
            remote.disconnected_by_user = true;
            remote.view = None;
            if let Some(sidebar) = self.connections.inactive.get_mut(&Tab::Remote(id)) {
                sidebar.playlists = Rc::default();
                sidebar.page = View::Library;
            }
            remote.failure = Some("Reconnect to browse this library.".into());
        }
        Ok(())
    }

    pub fn reconnect(&mut self, id: u64) -> Result<()> {
        if self.settings().tabs.contains(&id) && self.offline_reason(id).is_some() {
            #[cfg(unix)]
            if id == LOCAL {
                return self.set_daemon_mode(true);
            }
            if let Some(local) = self.settings().local(id).cloned() {
                self.open_local(&local);
                if self.ready(id) && self.settings().selected == id {
                    self.bind_tab(Tab::Local(id))?;
                }
                return Ok(());
            }
            let server = self.settings().remote(id).ok_or("Unknown server.")?.clone();
            self.open_session(&server)?;
        }
        Ok(())
    }

    fn open_session(&mut self, server: &Server) -> Result<()> {
        let id = server.id;
        if let Some(Ok(remote)) = self.connections.sessions.get_mut(&id) {
            // Retry on the original session so queued references can recover.
            if remote.disconnected_by_user
                || (remote.failure.is_some() && remote.opening.is_finished())
            {
                remote.opening = Remote::connect(
                    &mut remote.session,
                    self.musikcore.core(),
                    self.requests.inbox.clone(),
                    id,
                    remote.ticket,
                )?;
                remote.failure = None;
                remote.disconnected_by_user = false;
            }
        } else {
            let started = Remote::start(self, server);
            self.connections.sessions.insert(id, started);
        }
        Ok(())
    }

    pub fn apply_settings(&mut self, settings: LibrarySettings, startup: bool) -> Result<()> {
        settings.validate().map_err(|e| e.message)?;
        if !startup {
            self.persist(&settings)?;
        }
        self.activate_settings(settings, startup)
    }

    pub(super) fn activate_settings(
        &mut self,
        settings: LibrarySettings,
        startup: bool,
    ) -> Result<()> {
        let old = self.settings().clone();
        let mut focus = None;
        for server in &old.servers {
            let id = server.id;
            if !settings.remote(id).is_some_and(|updated| server.same_session(updated)) {
                self.disconnect(id)?;
                self.connections.sessions.remove(&id);
                self.connections.inactive.remove(&Tab::Remote(id));
            } else if old.tabs.contains(&id) && !settings.tabs.contains(&id) {
                self.disconnect(id)?;
            }
        }
        for local in &old.locals {
            if settings.local(local.id).is_none() {
                if self.connections.bound == Tab::Local(local.id) {
                    self.bind_tab(Tab::Local(LOCAL))?;
                }
                self.connections.inactive.remove(&Tab::Local(local.id));
                if let Some(Ok(mut removed)) = self.locals.remove(&local.id)
                    && let Err(error) = removed.indexer.cancel()
                {
                    self.report(
                        format!("Could not cancel the scan for {}. {error}", local.name),
                        true,
                        false,
                    );
                }
            }
        }
        for &id in &settings.tabs {
            /* only open new tabs or changed endpoints. editing another library
            must leave a failed or manually disconnected session alone. */
            if id == LOCAL
                || (old.tabs.contains(&id) && self.connections.sessions.contains_key(&id))
            {
                continue;
            }
            if let Some(local) = settings.local(id) {
                self.open_local(local);
            } else if let Some(server) = settings.remote(id) {
                self.open_session(server)?;
            }
            if !startup && !old.tabs.contains(&id) {
                focus = Some(id);
            }
        }
        let mut settings = settings;
        if let Some(id) = focus.filter(|id| self.ready(*id)) {
            self.connections.dirty |= settings.selected != id;
            settings.selected = id;
            focus = None;
        }
        let selected = settings.selected;
        let playback_changed = old
            .remote(selected)
            .zip(settings.remote(selected))
            .is_some_and(|(a, b)| a.control_playback_on_server != b.control_playback_on_server);
        self.connections.settings = settings;
        self.connections.pending = focus;
        let target = self.tab_for(selected);
        if self.connections.bound != target || playback_changed {
            self.bind_tab(target)?;
        }
        if startup {
            self.scan_on_startup();
        }
        Ok(())
    }

    fn tab_for(&self, id: u64) -> Tab {
        if !self.ready(id) {
            Tab::Local(LOCAL)
        } else if self.connections.sessions.contains_key(&id) {
            Tab::Remote(id)
        } else {
            Tab::Local(id)
        }
    }

    pub fn select_tab(&mut self, id: u64) -> Result<()> {
        if !self.settings().tabs.contains(&id) {
            return Err("This library tab is closed.".into());
        }
        self.connections.pending = None;
        if !self.disconnected_by_user(id) {
            self.reconnect(id)?;
        }
        let bound = self.tab_for(id);
        if bound != self.connections.bound {
            self.bind_tab(bound)?;
        }
        self.connections.dirty |= self.settings().selected != id;
        self.connections.settings.selected = id;
        Ok(())
    }

    pub(super) fn remote_changed(
        &mut self,
        id: u64,
        ticket: u64,
        error: Option<String>,
    ) -> Result<()> {
        let Some(Ok(remote)) = self.connections.sessions.get_mut(&id) else {
            return Ok(());
        };
        if remote.disconnected_by_user || remote.ticket != ticket || !remote.opening.is_finished() {
            return Ok(());
        }
        match remote.session.state() {
            RemoteState::Connected => {
                if remote.view.is_some() {
                    return Ok(());
                }
                match remote.session.library() {
                    Ok(view) => remote.view = Some(view),
                    Err(e) => {
                        remote.failure = Some(e.to_string());
                        return Ok(());
                    }
                }
                remote.failure = None;
                if self.connections.pending == Some(id) || self.settings().selected == id {
                    self.bind_tab(Tab::Remote(id))?;
                    self.connections.dirty |= self.settings().selected != id;
                    self.connections.settings.selected = id;
                    if self.connections.pending == Some(id) {
                        self.connections.pending = None;
                    }
                }
                return Ok(());
            }
            RemoteState::AuthenticationFailed => {
                remote.failure = Some("The server rejected the password.".into())
            }
            RemoteState::IncompatibleVersion => {
                remote.failure = Some("The server version is incompatible.".into())
            }
            _ => {
                remote.failure = error
                    .or_else(|| remote.failure.take())
                    .or_else(|| Some("The server disconnected.".into()));
            }
        }
        if let Some(error) = remote.failure.clone() {
            self.activity.append(&format!("{}: {error}", self.settings().title(id)));
        }
        if self.connections.bound == Tab::Remote(id) {
            self.bind_tab(Tab::Local(LOCAL))?;
        }
        if let Some(Ok(remote)) = self.connections.sessions.get_mut(&id) {
            remote.view = None;
            if let Some(sidebar) = self.connections.inactive.get_mut(&Tab::Remote(id)) {
                sidebar.playlists = Rc::default();
                sidebar.page = View::Library;
            }
        }
        Ok(())
    }

    pub fn toggle_server_playback(&mut self, id: u64) -> Result<()> {
        let Some(server) = self.connections.settings.servers.iter_mut().find(|s| s.id == id) else {
            return Err("This library tab is closed.".into());
        };
        server.control_playback_on_server = !server.control_playback_on_server;
        self.connections.dirty = true;
        if self.connections.bound == Tab::Remote(id) {
            self.bind_tab(Tab::Remote(id))?;
        }
        Ok(())
    }

    pub(crate) fn controls_server(&self, id: u64) -> bool {
        (id == LOCAL && self.daemon_mode())
            || self.settings().remote(id).is_some_and(|server| server.control_playback_on_server)
    }

    fn bind_tab(&mut self, id: Tab) -> Result<()> {
        let view = self.view(id);
        let destination = if matches!(id, Tab::Remote(key) if self.controls_server(key)) {
            PlaybackDestination::Remote(Some(view))
        } else {
            PlaybackDestination::Local
        };
        self.core().configure_playback_destination(destination).map_err(|e| e.to_string())?;
        self.core().set_library(Some(view)).map_err(|e| e.to_string())?;
        self.connections.inactive.insert(
            self.connections.bound,
            Sidebar {
                expanded: std::mem::take(&mut self.browse.expanded),
                nested_playlist: self.browse.nested_playlist,
                page: if self.browse.page == View::Queue {
                    View::Library
                } else {
                    self.browse.page
                },
                playlists: std::mem::take(&mut self.browse.playlists),
            },
        );
        let sidebar = self.connections.inactive.remove(&id).unwrap_or_default();
        self.connections.bound = id;
        self.index_dirty = false;
        self.saw_index_progress = false;
        self.index_updates = 0;
        self.refresh_index();
        self.requests.source_revision += 1;
        self.browse = Browsing {
            page: if self.browse.page == View::Queue {
                View::Queue
            } else {
                sidebar.page
            },
            expanded: sidebar.expanded,
            nested_playlist: sidebar.nested_playlist,
            playlists: sidebar.playlists,
            revision: self.browse.revision + 1,
            source: self.library().scope().map_err(|e| e.to_string())?.sources.and_then(
                |mut ids| {
                    if ids.len() == 1 {
                        ids.pop()
                    } else {
                        None
                    }
                },
            ),
            ..Default::default()
        };
        self.browse.sort_playlists();
        self.window = TrackWindow::default();
        self.queue_snapshot = None;
        self.notice = None;
        self.update_player();
        self.refresh()?;
        self.update_cover()?;
        self.refresh_lists()
    }

    /* cached source branches can include playlists excluded by a scoped reread. */
    pub(super) fn apply_sidebar_edit(&mut self, change: Payload) -> Result<bool> {
        let (id, saved) = match change {
            Payload::PlaylistSaved(entry) => (entry.id.clone(), Some(entry)),
            Payload::PlaylistDeleted(id) => (id, None),
            _ => return Ok(false),
        };
        let belongs = |view: &::musikcore::Library| {
            view.playlist_id_from_raw(id.as_raw()).is_ok_and(|candidate| candidate == id)
        };
        if belongs(self.library()) {
            Rc::make_mut(&mut self.browse.playlists).retain(|p| p.id != id);
            if let Some(entry) = saved {
                Rc::make_mut(&mut self.browse.playlists).push(entry);
                self.browse.sort_playlists();
            } else if self.browse.page == View::Playlist(id.as_raw()) {
                self.navigate(View::Library)?;
            }
            return Ok(true);
        }
        let sidebar = if let Some((&key, _)) =
            self.locals.iter().find(|(_, local)| local.as_ref().is_ok_and(|l| belongs(&l.view)))
        {
            self.connections.inactive.get_mut(&Tab::Local(key))
        } else {
            let session =
                self.connections.sessions.iter().find_map(|(key, remote)| {
                    belongs(remote.as_ref().ok()?.view()?).then_some(*key)
                });
            session.and_then(|id| self.connections.inactive.get_mut(&Tab::Remote(id)))
        };
        if let Some(sidebar) = sidebar {
            Rc::make_mut(&mut sidebar.playlists).retain(|p| p.id != id);
            if let Some(entry) = saved {
                Rc::make_mut(&mut sidebar.playlists).push(entry);
            } else if sidebar.page == View::Playlist(id.as_raw()) {
                sidebar.page = View::Library;
            }
        }
        Ok(false)
    }

    pub(super) fn remote_playlist_view(&self) -> ::musikcore::Result<::musikcore::Library> {
        /* a second view shares the connection without inheriting the track filter. */
        let Tab::Remote(id) = self.connections.bound else {
            unreachable!("remote playlist query requires a remote library");
        };
        self.connections.sessions[&id].as_ref().expect("bound remote").session.library()
    }

    pub(super) fn view(&self, tab: Tab) -> &::musikcore::Library {
        match tab {
            Tab::Local(id) => &self.locals[&id].as_ref().expect("bound local library").view,
            Tab::Remote(id) => self.connections.sessions[&id]
                .as_ref()
                .ok()
                .and_then(Remote::view)
                .expect("bound remote library"),
        }
    }
}
