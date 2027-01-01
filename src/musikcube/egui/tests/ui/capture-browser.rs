/* GPU captures use the real SDK and isolated fixture and remote libraries. selecting
an editor here is test setup; normal builds contain none of these entry points. */
use super::*;
impl Browser {
    /* select the requested reference state using the same adapters as the UI. */
    pub(super) fn prepare_capture(&mut self, ctx: &egui::Context) -> Result<()> {
        if std::env::var_os("MUSIKCUBE_CAPTURE_TO").is_none() {
            return Ok(());
        }
        self.reveal_startup_track = false;
        let view = std::env::var("MUSIKCUBE_CAPTURE_VIEW").unwrap_or_else(|_| "library".into());
        if view.starts_with("remote") {
            let id =
                self.library.settings().servers.first().ok_or("No saved remote for capture")?.id;
            let mut settings = self.library.settings().clone();
            settings.set_open(id, true);
            settings.selected = id;
            self.library.apply_settings(settings, true)?;
            self.capture_wait(ctx, |c| {
                c.using_remote()
                    && !c.browse.searching
                    && !c.categories_loading()
                    && c.row(0).is_some()
            })?;
            self.dialogs.open = None;
        }
        match view.as_str() {
            "sidebar" => {
                self.capture_wait(ctx, |c| c.requests_idle())?;
                let entry = self
                    .library
                    .browse
                    .playlists
                    .iter()
                    .find(|p| p.source.is_some())
                    .ok_or("Sidebar preview needs a source playlist")?;
                self.library.browse.expanded.insert(entry.source.as_ref().unwrap().as_raw());
                self.library.browse.nested_playlist = true;
                self.library.navigate(Page::Playlist(entry.id.as_raw()))?;
            }
            "search" => {
                self.library.browse.filter = "Artist 002".into();
                self.library.refresh()?;
                self.capture_wait(ctx, |c| {
                    !c.browse.searching && !c.categories_loading() && c.row(0).is_some()
                })?;
            }
            "playing" | "selected-playing" | "queue" | "remote-playing" => {
                self.library.play(0, self.library.ids()[0])?;
                self.capture_wait(ctx, |c| {
                    c.playback_state.transport_state == ::musikcore::PlaybackTransportState::Playing
                })?;
                self.selected.clear();
                if view != "playing" {
                    self.selected.select(0, false, false);
                }
                self.selection_revision = self.library.browse.revision;
                if view == "queue" {
                    self.library.navigate(Page::Queue)?;
                }
            }
            "categories" => {
                self.capture_wait(ctx, |c| !c.browse.searching && !c.categories_loading())?;
                for field in [0, 1, 2] {
                    let choice = self.library.browse.categories[field]
                        .choices
                        .values()
                        .next()
                        .ok_or("Missing fixture category")?
                        .clone();
                    self.library.select_category(field, Some(choice));
                    self.library.refresh()?;
                    self.capture_wait(ctx, |c| !c.browse.searching && !c.categories_loading())?;
                }
            }
            "local-libraries" => {
                self.dialogs.local_libraries(&mut self.library, crate::libraries::LOCAL)
            }
            "equalizer" => self.dialogs.equalizer(self.library.core())?,
            "visualizers" => {
                let names = self.library.core().visualizers().list().map_err(|e| e.to_string())?;
                self.dialogs.visualizers(names);
            }
            "settings" => self.dialogs.settings(self.library.core())?,
            "advanced" => self.dialogs.advanced(self.library.core())?,
            "server" => self.dialogs.local_server(&mut self.library),
            "connections" | "remove-connection" => {
                self.dialogs.connections(&self.library);
                if view == "remove-connection"
                    && let Some(Editor::Connections(manager)) = &mut self.dialogs.open
                {
                    manager.request_removal();
                }
            }
            "smart-playlist" => {
                let target = self
                    .library
                    .browse
                    .playlists
                    .iter()
                    .find(|p| p.kind == ::musikcore::PlaylistKind::Smart)
                    .map(|p| p.id.clone());
                self.dialogs.smart = Some(crate::smart::Editor::new(&self.library, target));
            }
            "new-playlist" => self.begin_playlist_edit(None, String::new(), None),
            _ => {}
        }
        crate::capture::prepare(&mut self.library, ctx)?;
        Ok(())
    }
    /* stress metadata wrapping without mutating files or an actual playback session. */
    pub(super) fn apply_capture_fixture(&mut self) {
        if std::env::var("MUSIKCUBE_CAPTURE_VIEW").as_deref() == Ok("long-metadata") {
            self.library.playing = crate::model::Row {
                id: 1,
                title: "An exceptionally long track title — with words and anunbrokenidentifierthatmustneverpushtransportcontrolsaway".repeat(2),
                artist: "Artist with an exceptionally long name".into(),
                album: "A long album title that should truncate gracefully".into(),
                duration: 3601.0,
                ..Default::default()
            };
            self.library.playback_state.stream = ::musikcore::StreamState::Playing;
            self.library.playback_state.transport_state =
                ::musikcore::PlaybackTransportState::Playing;
            self.library.playback_state.duration = Some(3601.0);
            self.library.playback_state.position = 75.0;
        }
    }
    /* bound capture setup while allowing asynchronous remote and metadata reads. */
    fn capture_wait(
        &mut self,
        ctx: &egui::Context,
        predicate: impl Fn(&Library) -> bool,
    ) -> Result<()> {
        let deadline = Instant::now() + Duration::from_secs(20);
        while Instant::now() < deadline {
            self.library.dispatch(ctx)?;
            if self.library.count() > 0 {
                self.library.viewport(0..self.library.count().min(40), ctx);
            }
            if predicate(&self.library) {
                return Ok(());
            }
            if let Some(notice) = self.library.notice.as_ref().filter(|n| n.error) {
                return Err(notice.text.clone());
            }
            std::thread::park_timeout(Duration::from_millis(5));
        }
        Err("Timed out preparing capture view.".into())
    }
}
