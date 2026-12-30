use super::*;
use crate::profiles::{LOCAL, Profiles, Server};
use ::musikcore::{PlaybackDestination, RemoteSession, RemoteState};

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
        let endpoint = crate::profiles::endpoint(server, owner.core())?;
        let mut session = RemoteSession::new(endpoint.options()).map_err(|e| e.to_string())?;

        /* a replacement can reuse the profile ID while callbacks from the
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
                let error = result.err().map(|e| {
                    if e.kind == ::musikcore::ErrorKind::Io {
                        "Could not reach the server. Check the host and port.".to_owned()
                    } else {
                        e.message
                    }
                });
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

#[derive(Default)]
pub(super) struct Connections {
    inactive: HashMap<Option<u64>, Sidebar>,
    pub(super) profiles: Profiles,
    pub(super) sessions: HashMap<u64, Result<Remote>>,
    /* bind a session only after login. None uses the embedded library,
    including while the selected tab is offline. Some(LOCAL) is the daemon. */
    pub(super) bound: Option<u64>,
    pending: Option<u64>,
    dirty: bool,
}

impl Library {
    pub fn take_profiles_changed(&mut self) -> bool {
        std::mem::take(&mut self.connections.dirty)
    }

    pub fn profiles(&self) -> &Profiles {
        &self.connections.profiles
    }

    pub fn using_remote(&self) -> bool {
        self.connections.bound.is_some()
    }

    pub fn remote_loading(&self) -> bool {
        self.using_remote() && self.browse.searching && self.window.tracks.is_none()
    }

    pub fn offline_reason(&self, id: u64) -> Option<&str> {
        match self.connections.sessions.get(&id)? {
            Ok(remote) => remote.failure.as_deref(),
            Err(error) => Some(error),
        }
    }

    pub fn ready(&self, id: u64) -> bool {
        (id == LOCAL && !self.daemon_mode())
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
            if self.connections.bound.is_some() {
                self.bind_tab(None)?;
            }
            self.connections.sessions.remove(&LOCAL);
            self.connections.inactive.remove(&Some(LOCAL));
            self.core()
                .plugins()
                .apply_settings(crate::settings::SERVER_ID)
                .map_err(|e| e.to_string())?;
        }
        self.connections.pending = None;
        self.connections.dirty |= self.profiles().selected != LOCAL;
        self.connections.profiles.selected = LOCAL;
        Ok(())
    }

    pub fn move_tab(&mut self, from: usize, to: usize) {
        let tabs = &mut self.connections.profiles.tabs;
        if from < tabs.len() && to < tabs.len() {
            let id = tabs.remove(from);
            tabs.insert(to, id);
            self.connections.dirty = true;
        }
    }

    pub fn close_tab(&mut self, id: u64) -> Result<()> {
        self.disconnect(id)?;
        self.connections.profiles.set_open(id, false);
        self.connections.dirty = true;
        Ok(())
    }

    fn disconnected_by_user(&self, id: u64) -> bool {
        matches!(self.connections.sessions.get(&id), Some(Ok(remote)) if remote.disconnected_by_user)
    }

    pub fn disconnect(&mut self, id: u64) -> Result<()> {
        if id == LOCAL {
            return Ok(());
        }
        if self.connections.bound == Some(id) {
            self.bind_tab(None)?;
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
            if let Some(sidebar) = self.connections.inactive.get_mut(&Some(id)) {
                sidebar.playlists = Rc::default();
                sidebar.page = View::Library;
            }
            remote.failure = Some("Reconnect to browse this library.".into());
        }
        Ok(())
    }

    pub fn reconnect(&mut self, id: u64) -> Result<()> {
        if self.profiles().tabs.contains(&id) && self.offline_reason(id).is_some() {
            #[cfg(unix)]
            if id == LOCAL {
                return self.set_daemon_mode(true);
            }
            let server = self.profiles().get(id).unwrap().clone();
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

    pub fn apply_profiles(&mut self, profiles: Profiles, startup: bool) -> Result<()> {
        profiles.validate().map_err(|e| e.message)?;
        let old = self.profiles().clone();
        let mut focus = None;
        for server in &old.servers {
            let id = server.id;
            if !profiles.get(id).is_some_and(|updated| server.same_session(updated)) {
                self.disconnect(id)?;
                self.connections.sessions.remove(&id);
                self.connections.inactive.remove(&Some(id));
            } else if old.tabs.contains(&id) && !profiles.tabs.contains(&id) {
                self.close_tab(id)?;
            }
        }
        for &id in &profiles.tabs {
            if id == LOCAL || (old.tabs.contains(&id) && self.disconnected_by_user(id)) {
                continue;
            }
            self.open_session(profiles.get(id).unwrap())?;
            if !startup && !old.tabs.contains(&id) {
                focus = Some(id);
            }
        }
        let mut profiles = profiles;
        if let Some(id) = focus.filter(|id| self.ready(*id)) {
            profiles.selected = id;
            focus = None;
        }
        let selected = profiles.selected;
        let playback_changed = old
            .get(selected)
            .zip(profiles.get(selected))
            .is_some_and(|(a, b)| a.control_playback_on_server != b.control_playback_on_server);
        self.connections.dirty |= !startup;
        self.connections.profiles = profiles;
        self.connections.pending = focus;
        let target = self.session_for(selected);
        if self.ready(selected) && (self.connections.bound != target || playback_changed) {
            self.bind_tab(target)?;
        }
        Ok(())
    }

    fn session_for(&self, id: u64) -> Option<u64> {
        (self.ready(id) && self.connections.sessions.contains_key(&id)).then_some(id)
    }

    pub fn select_tab(&mut self, id: u64) -> Result<()> {
        if !self.profiles().tabs.contains(&id) {
            return Err("This connection is closed.".into());
        }
        self.connections.pending = None;
        if !self.disconnected_by_user(id) {
            self.reconnect(id)?;
        }
        let bound = self.session_for(id);
        if bound != self.connections.bound {
            self.bind_tab(bound)?;
        }
        self.connections.dirty |= self.profiles().selected != id;
        self.connections.profiles.selected = id;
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
                if self.connections.pending == Some(id) || self.profiles().selected == id {
                    self.bind_tab(Some(id))?;
                    self.connections.dirty |= self.profiles().selected != id;
                    self.connections.profiles.selected = id;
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
            self.activity.append(&format!("{}: {error}", self.profiles().title(id)));
        }
        if self.connections.bound == Some(id) {
            self.bind_tab(None)?;
        }
        if let Some(Ok(remote)) = self.connections.sessions.get_mut(&id) {
            remote.view = None;
            if let Some(sidebar) = self.connections.inactive.get_mut(&Some(id)) {
                sidebar.playlists = Rc::default();
                sidebar.page = View::Library;
            }
        }
        Ok(())
    }

    pub fn toggle_server_playback(&mut self, id: u64) -> Result<()> {
        let Some(server) = self.connections.profiles.servers.iter_mut().find(|s| s.id == id) else {
            return Err("This connection is closed.".into());
        };
        server.control_playback_on_server = !server.control_playback_on_server;
        self.connections.dirty = true;
        if self.connections.bound == Some(id) {
            self.bind_tab(Some(id))?;
        }
        Ok(())
    }

    pub(crate) fn controls_server(&self, id: u64) -> bool {
        (id == LOCAL && self.daemon_mode())
            || self.profiles().get(id).is_some_and(|server| server.control_playback_on_server)
    }

    fn bind_tab(&mut self, id: Option<u64>) -> Result<()> {
        let view = self.view(id);
        let destination = if id.is_some_and(|key| self.controls_server(key)) {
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
        let sidebar = if belongs(&self.local) {
            self.connections.inactive.get_mut(&None)
        } else {
            let session =
                self.connections.sessions.iter().find_map(|(key, remote)| {
                    belongs(remote.as_ref().ok()?.view()?).then_some(*key)
                });
            session.and_then(|id| self.connections.inactive.get_mut(&Some(id)))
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
        self.connections.sessions[&self.connections.bound.expect("remote library")]
            .as_ref()
            .expect("bound remote")
            .session
            .library()
    }

    pub(super) fn view(&self, id: Option<u64>) -> &::musikcore::Library {
        let Some(id) = id else {
            return &self.local;
        };
        self.connections.sessions[&id]
            .as_ref()
            .ok()
            .and_then(Remote::view)
            .expect("bound remote library")
    }
}
