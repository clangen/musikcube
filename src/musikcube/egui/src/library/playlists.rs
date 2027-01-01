use super::*;

/* compare digit runs by significant length, then their digits. even a long
number in a playlist title never has to fit into an integer. */
fn natural_key(title: &str) -> Vec<(u8, usize)> {
    let lower = title.to_lowercase();
    let mut key = Vec::with_capacity(lower.len());
    for run in lower.as_bytes().chunk_by(|a, b| a.is_ascii_digit() == b.is_ascii_digit()) {
        if run[0].is_ascii_digit() {
            let first = run.iter().position(|b| *b != b'0').unwrap_or(run.len());
            key.push((b'0', run.len() - first));
            key.extend(run[first..].iter().map(|&digit| (digit, 0)));
        } else {
            key.extend(run.iter().map(|&byte| (byte, 0)));
        }
    }
    key
}

impl Browsing {
    pub(super) fn sync_playlist_selection(&mut self) {
        if let View::Playlist(id) = self.page
            && let Some(entry) = self.playlists.iter().find(|p| p.id.as_raw() == id)
        {
            if let Some(source) = &entry.source {
                if self.nested_playlist || self.source.is_some() {
                    self.expanded.insert(source.as_raw());
                    self.nested_playlist = true;
                }
            } else {
                self.nested_playlist = false;
            }
        }
    }

    // Keep a just-saved entry in the same position as the subsequent library
    // refresh. Compute the case-insensitive key only once per name.
    pub(super) fn sort_playlists(&mut self) {
        Rc::make_mut(&mut self.playlists).sort_by_cached_key(|entry| {
            (
                entry.kind != ::musikcore::PlaylistKind::Smart,
                natural_key(&entry.name),
                entry.id.as_raw(),
            )
        });
    }
}

impl Library {
    #[cfg(feature = "checks")]
    pub fn reorder(&mut self, from: usize, to: usize) -> Result<()> {
        self.reorder_rows(&[from], to + usize::from(to > from)).map(|_| ())
    }
    pub fn writing(&self) -> bool {
        self.requests.active.values().any(|(_, kind)| matches!(kind, Kind::Write(_)))
    }
    pub fn writable(&self) -> bool {
        self.library().status().is_ok_and(|status| {
            status.capabilities.contains(::musikcore::LibraryCapabilities::WRITE)
        })
    }
    pub fn supports_smart_playlists(&self) -> bool {
        use ::musikcore::LibraryCapabilities as Caps;
        !self.remote_loading()
            && self.library().status().is_ok_and(|status| {
                status.capabilities.contains(Caps::WRITE)
                    && status.capabilities.contains(Caps::SMART_PLAYLISTS)
            })
    }

    pub(super) fn manual_target(&self, id: i64) -> bool {
        self.browse
            .playlists
            .iter()
            .any(|p| p.id.as_raw() == id && p.kind == ::musikcore::PlaylistKind::Manual)
    }

    pub fn mutable_rows(&self) -> bool {
        match self.browse.page {
            View::Queue => true,
            View::Playlist(id) => self.manual_target(id),
            View::Library => false,
        }
    }

    // A fixed copy must use the snapshot the user opened. A fresh evaluation
    // could change its membership while the name prompt is on screen.
    pub fn open_snapshot(&self, id: i64, revision: u64) -> Option<&::musikcore::TrackList> {
        if self.browse.page != View::Playlist(id)
            || self.browse.revision != revision
            || self.browse.searching
        {
            return None;
        }
        self.window.tracks.as_ref()
    }

    pub fn open_saved(&mut self, entry: ::musikcore::Playlist) -> Result<()> {
        let id = entry.id.as_raw();
        let editing = self.browse.page == View::Playlist(id);
        if !editing {
            self.browse.nested_playlist = entry.source.is_some();
        }
        Rc::make_mut(&mut self.browse.playlists).retain(|p| p.id != entry.id);
        Rc::make_mut(&mut self.browse.playlists).push(entry);
        self.browse.sort_playlists();
        self.browse.source_changed = true;
        self.refresh_playlists()?;
        self.navigate(View::Playlist(id))?;
        self.browse.sync_playlist_selection();
        Ok(())
    }

    pub fn playlist_name(&self, id: i64) -> String {
        self.browse
            .playlists
            .iter()
            .find(|p| p.id.as_raw() == id)
            .map_or_else(|| "Playlist".into(), |p| p.name.clone())
    }
    pub(super) fn playlist_id(&self, id: i64) -> Result<::musikcore::PlaylistId> {
        self.browse
            .playlists
            .iter()
            .find(|playlist| playlist.id.as_raw() == id)
            .map(|playlist| playlist.id.clone())
            .ok_or_else(|| "This playlist is no longer in the selected library.".into())
    }

    pub(super) fn track_ids_for_edit(&self, ids: &[i64]) -> Result<Vec<::musikcore::TrackId>> {
        ids.iter()
            .map(|&id| self.library().track_id_from_raw(id).map_err(|error| error.to_string()))
            .collect()
    }

    pub fn create_playlist(
        &mut self,
        source: Option<::musikcore::SourceId>,
        name: &str,
        ids: &[i64],
        message: &str,
    ) -> Result<()> {
        if self.writing() {
            return Err("Wait for the current playlist edit to finish.".into());
        }
        let tracks = self.track_ids_for_edit(ids)?;
        let owner = source.clone();
        let title = name.to_owned();
        self.request(
            Kind::Write(message.into()),
            |c, done| {
                if let Some(source) = &source {
                    c.library().create_source_playlist(c.core(), source, name, &tracks, done)
                } else {
                    c.library().create_playlist(c.core(), name, &tracks, done)
                }
            },
            move |id| match id {
                Some(id) => Payload::PlaylistSaved(::musikcore::Playlist {
                    id,
                    kind: ::musikcore::PlaylistKind::Manual,
                    name: title,
                    source: owner,
                }),
                None => Payload::Written,
            },
        )?;
        Ok(())
    }
    pub fn append_tracks(&mut self, playlist: i64, ids: &[i64], notify: bool) -> Result<()> {
        let tracks = self.make_result(ids)?;
        self.append_selection(playlist, &tracks, notify)
    }

    pub fn append_selection(&mut self, playlist: i64, tracks: &Tracks, notify: bool) -> Result<()> {
        if self.writing() {
            return Err("Wait for the current playlist edit to finish.".into());
        }
        if !self.manual_target(playlist) {
            return Err("Choose a manual playlist.".into());
        }
        let message = if notify {
            format!("Added to {}.", self.playlist_name(playlist))
        } else {
            String::new()
        };
        let target = self.playlist_id(playlist)?;
        self.request(
            Kind::Write(message),
            |c, done| c.library().append_tracks_to_playlist(c.core(), &target, tracks, done),
            move |_| Payload::PlaylistContentsChanged(playlist),
        )?;
        Ok(())
    }
    #[cfg(feature = "checks")]
    pub fn append(&mut self, playlist: i64, track: i64) -> Result<()> {
        self.append_tracks(playlist, &[track], true)
    }
    pub fn rename(&mut self, playlist: i64, name: &str) -> Result<()> {
        if self.writing() {
            return Err("Wait for the current playlist edit to finish.".into());
        }
        let mut entry = self
            .browse
            .playlists
            .iter()
            .find(|p| p.id.as_raw() == playlist)
            .cloned()
            .ok_or("This playlist is no longer in the selected library.")?;
        entry.name = name.to_owned();
        let id = entry.id.clone();
        self.request(
            Kind::Write("Playlist renamed.".into()),
            |c, done| c.library().rename_playlist(c.core(), &id, name, done),
            move |_| Payload::PlaylistSaved(entry),
        )?;
        Ok(())
    }
    pub fn delete(&mut self, playlist: i64) -> Result<()> {
        if self.writing() {
            return Err("Wait for the current playlist edit to finish.".into());
        }
        let playlist = self.playlist_id(playlist)?;
        let id = playlist.clone();
        self.request(
            Kind::Write("Playlist deleted.".into()),
            |c, done| c.library().delete_playlist(c.core(), &playlist, done),
            move |_| Payload::PlaylistDeleted(id),
        )?;
        Ok(())
    }
    #[cfg(feature = "checks")]
    pub fn remove(&mut self, row: usize) -> Result<()> {
        self.remove_rows(&[row])
    }
}
