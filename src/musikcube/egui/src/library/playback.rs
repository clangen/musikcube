use super::*;

impl Library {
    // The queue snapshot knows which library owns a track before its metadata
    // page arrives. Use it to keep offline rows recognizable while scrolling.
    pub fn queue_library(&self, index: usize) -> (Option<&str>, bool) {
        if self.browse.page != View::Queue {
            return (None, false);
        }
        if self.window.ids[index] == 0 {
            // Server queues can have display-only entries with no local ID.
            return (
                None,
                !matches!(self.connections.bound, Tab::Remote(id) if self.controls_server(id)),
            );
        }
        let Some(library) = self
            .window
            .tracks
            .as_ref()
            .and_then(|tracks| tracks.track(index).ok())
            .and_then(|track| track.library().ok())
        else {
            return (None, true);
        };
        if let Some(id) = self.local_id(&library) {
            return (Some(self.settings().title(id)), false);
        }
        let name = self.connections.sessions.iter().find_map(|(id, remote)| {
            remote.as_ref().ok()?.view()?.same_library(&library).then(|| self.settings().title(*id))
        });
        let connected = library
            .status()
            .is_ok_and(|status| status.connection == ::musikcore::LibraryConnection::Connected);
        (name.or(connected.then_some("Remote")), !connected)
    }

    pub fn queue(&self) -> Result<Queue> {
        self.playback()?.borrow().queue().map_err(|e| e.to_string())
    }

    pub(super) fn refresh_queue(&mut self) -> Result<()> {
        /* a newly selected server sends its first queue asynchronously.
        the next playback or queue event will refresh the empty view. */
        let queue = match self.playback()?.borrow().queue() {
            Ok(queue) => queue,
            Err(error) if error.kind == ::musikcore::ErrorKind::Busy => return Ok(()),
            Err(error) => return Err(error.to_string()),
        };
        if self.window.tracks.is_some()
            && self.queue_snapshot.as_ref().is_some_and(|old| queue.same_rows(old))
        {
            self.queue_snapshot = Some(queue);
            return Ok(());
        }
        match queue.tracks() {
            Ok(tracks) => self.adopt(tracks),
            Err(error) if error.kind == ::musikcore::ErrorKind::NotFound => {
                self.cancel_reads(Kind::metadata_read);
                if self.window.tracks.is_some() {
                    self.browse.revision += 1;
                }
                self.window = TrackWindow::default();
            }
            Err(error) => return Err(error.to_string()),
        }
        self.queue_snapshot = Some(queue);
        Ok(())
    }

    pub fn play(&mut self, row: usize, expected: i64) -> Result<()> {
        if self.window.ids.get(row).copied() != Some(expected) {
            return Err("The track list changed. Select the track again.".into());
        }
        if self.browse.page == View::Queue {
            let queue = self.queue()?;
            self.validate_queue(&queue)?;
            self.playback()?.borrow_mut().play_row(&queue, row).map_err(|e| {
                if e.kind == ::musikcore::ErrorKind::NotFound {
                    "Could not play the selected track because it is unavailable.".to_owned()
                } else {
                    e.to_string()
                }
            })?;
        } else {
            self.playback()?
                .borrow_mut()
                .play(self.window.tracks.as_ref().ok_or("No track result")?, row)
                .map_err(|e| e.to_string())?;
        }
        Ok(())
    }

    pub(super) fn validate_queue(&self, queue: &Queue) -> Result<()> {
        if !self.queue_snapshot.as_ref().is_some_and(|shown| queue.same_rows(shown)) {
            return Err("The queue changed. Try the action again.".into());
        }
        Ok(())
    }

    pub(super) fn play_result(&mut self, tracks: &Tracks) -> Result<()> {
        self.playback()?.borrow_mut().play(tracks, 0).map_err(|e| e.to_string())?;
        Ok(())
    }

    fn selection(&self, rows: &[usize]) -> Result<Tracks> {
        if self.browse.page == View::Queue {
            self.validate_queue(&self.queue()?)?;
        }
        self.window
            .tracks
            .as_ref()
            .ok_or("No track selection")?
            .copy_rows(rows)
            .map_err(|error| error.to_string())
    }

    pub fn playlist_compatible(&self, mut rows: impl Iterator<Item = usize>) -> bool {
        self.browse.page != View::Queue
            || self.window.tracks.as_ref().is_some_and(|tracks| {
                rows.all(|row| {
                    tracks
                        .track(row)
                        .and_then(|track| track.library())
                        .is_ok_and(|library| library.same_library(self.library()))
                })
            })
    }

    pub fn playlist_selection(&self, rows: &[usize]) -> Result<Tracks> {
        if !self.playlist_compatible(rows.iter().copied()) {
            return Err("Choose tracks from the playlist’s library only.".into());
        }
        self.selection(rows)
    }

    pub fn play_rows(&mut self, rows: &[usize]) -> Result<()> {
        let tracks = self.selection(rows)?;
        self.play_result(&tracks)
    }
    pub fn playback_ready(&self) -> bool {
        let selected = self.settings().selected;
        let remote = self.controls_server(selected);
        if remote && Tab::Remote(selected) != self.connections.bound {
            return false;
        }
        self.playback().is_ok_and(|playback| {
            playback.borrow().status().is_ok_and(|status| {
                status.availability == ::musikcore::PlaybackAvailability::Ready
                    && status.remote == remote
            })
        })
    }
    pub fn queue_playlist(&mut self, id: i64) -> Result<()> {
        let playlist = self.playlist_id(id)?;
        self.request(
            Kind::QueuePlaylist,
            |c, done| c.library().playlist(c.core(), &playlist, done),
            Payload::Tracks,
        )?;
        Ok(())
    }
    pub fn queue_rows(
        &mut self,
        rows: &[usize],
        position: ::musikcore::InsertPosition,
    ) -> Result<()> {
        let result = self.selection(rows)?;
        self.insert(&result, position)
    }
    pub(super) fn insert(
        &mut self,
        tracks: &Tracks,
        position: ::musikcore::InsertPosition,
    ) -> Result<()> {
        self.playback()?.borrow_mut().insert(tracks, position).map_err(|e| e.to_string())?;
        Ok(())
    }
    pub fn clear_queue(&mut self, shown: &Queue) -> Result<()> {
        if !shown.same_rows(&self.queue()?) {
            return Err("The queue changed. Try the action again.".into());
        }
        self.playback()?.borrow_mut().clear_queue().map_err(|e| e.to_string())
    }

    pub fn remove_rows(&mut self, rows: &[usize]) -> Result<()> {
        self.validate_rows(rows)?;
        match self.browse.page {
            View::Queue => {
                let queue = self
                    .queue_snapshot
                    .as_ref()
                    .ok_or("The queue changed. Select tracks again.")?;
                self.playback()?.borrow_mut().remove_rows(queue, rows).map_err(|e| e.to_string())
            }
            View::Playlist(id) => {
                if self.writing() {
                    return Err("Wait for the current playlist edit to finish.".into());
                }
                if !self.manual_target(id) {
                    return Err("Smart playlist membership is determined by its rules.".into());
                }
                let playlist = self.playlist_id(id)?;
                self.request(
                    Kind::Write("Tracks removed.".into()),
                    |c, done| c.library().remove_playlist_rows(c.core(), &playlist, rows, done),
                    move |_| Payload::PlaylistContentsChanged(id),
                )?;
                Ok(())
            }
            _ => Ok(()),
        }
    }
    pub(super) fn validate_rows(&self, rows: &[usize]) -> Result<()> {
        if rows.is_empty()
            || rows.windows(2).any(|pair| pair[0] >= pair[1])
            || rows.last().is_some_and(|row| *row >= self.count())
        {
            return Err("The track selection changed. Select the tracks again.".into());
        }
        Ok(())
    }
    pub fn reorder_rows(&mut self, rows: &[usize], insertion: usize) -> Result<Vec<usize>> {
        self.validate_rows(rows)?;
        let mut ids = self.window.ids.clone();
        let positions =
            model::move_rows(&mut ids, rows, insertion).ok_or("Invalid drop position")?;
        match self.browse.page {
            View::Playlist(id) => {
                if self.writing() {
                    return Err("Wait for the current playlist edit to finish.".into());
                }
                if !self.manual_target(id) {
                    return Err("Smart playlist membership is determined by its rules.".into());
                }
                let playlist = self.playlist_id(id)?;
                self.request(
                    Kind::Write(String::new()),
                    |c, done| {
                        c.library().move_playlist_rows(c.core(), &playlist, rows, insertion, done)
                    },
                    move |_| Payload::PlaylistContentsChanged(id),
                )?;
            }
            View::Queue => {
                let queue = self.queue()?;
                self.validate_queue(&queue)?;
                let mut current: Vec<_> = (0..self.count()).collect();
                let mut moves: Vec<_> =
                    rows.iter().copied().zip(positions.iter().copied()).collect();
                /* move the trailing selected row first when shifting right,
                so later moves cannot displace a row already put in its slot. */
                if positions[0] >= rows[0] {
                    moves.reverse();
                }
                for (original, target) in moves {
                    let from =
                        current.iter().position(|row| *row == original).expect("selected row");
                    if from != target {
                        let queue = self.queue()?;
                        self.playback()?
                            .borrow_mut()
                            .move_row(&queue, from, target)
                            .map_err(|e| e.to_string())?;
                        model::move_row(&mut current, from, target);
                    }
                }
                self.cancel_query();
                self.refresh_queue()?;
            }
            _ => return Err("Only queues and playlists can be reordered.".into()),
        }
        Ok(positions)
    }
    pub(super) fn playback(&self) -> Result<Rc<RefCell<::musikcore::Playback>>> {
        self.playback.upgrade().ok_or_else(|| "Playback session is closed.".into())
    }

    pub fn update_player(&mut self) {
        let Some(playback) = self.playback.upgrade() else {
            return;
        };
        if let Ok(playback_state) = playback.borrow().state() {
            self.playback_state = playback_state;
        }
        self.playing = playback
            .borrow()
            .current_metadata()
            .ok()
            .and_then(|page| {
                let row = page.row(0)?;
                let text = |key| row.get_named(key).ok().flatten().unwrap_or_default().to_owned();
                Some(Row {
                    id: row.id(),
                    library_name: None,
                    unavailable: false,
                    source_id: text(track_fields::SOURCE_ID).parse().ok(),
                    title: text(track_fields::TITLE),
                    artist: text(track_fields::ARTIST),
                    album: text(track_fields::ALBUM),
                    duration: text(track_fields::DURATION).parse().unwrap_or(0.0),
                    genre: text(track_fields::GENRE),
                })
            })
            .unwrap_or_default();
        self.playback_key = playback
            .borrow()
            .current_track()
            .and_then(|track| track.library())
            .ok()
            .and_then(|library| {
                if let Some(id) = self.local_id(&library) {
                    Some(self.local_key(id))
                } else {
                    self.connections
                        .sessions
                        .values()
                        .flatten()
                        .find(|remote| remote.view().is_some_and(|view| library.same_library(view)))
                        .map(|remote| remote.key.clone())
                }
            });
    }

    pub(super) fn update_cover(&mut self) -> Result<()> {
        let identity =
            (self.playback_key.clone(), self.playing.album.clone(), self.playing.artist.clone());
        if identity == self.artwork.track {
            return Ok(());
        }
        self.artwork.track = identity;
        self.artwork.revision += 1;
        self.artwork.id = 0;
        self.artwork.pending = false;
        self.artwork.texture = None;
        self.artwork.library = None;
        if self.playing.id == 0 {
            return Ok(());
        }
        /* artwork follows the playing track's library, even while browsing
        another source. IDs must never cross library generations. */
        let Ok(track) = self.playback()?.borrow().current_track() else {
            return Ok(());
        };
        self.artwork.library = Some(track.library().map_err(|error| error.to_string())?);
        let epoch = self.artwork.revision;
        self.request(
            Kind::CoverId(epoch),
            move |c, done| track.read(c.core(), &[track_fields::THUMBNAIL_ID], done),
            |page| {
                Payload::CoverId(
                    page.row(0)
                        .and_then(|row| row.get(0).ok().flatten())
                        .and_then(|value| value.parse().ok())
                        .unwrap_or(0),
                )
            },
        )?;
        Ok(())
    }
    pub(super) fn request_cover(&mut self, ui: &egui::Context, id: i64) -> Result<()> {
        if id <= 0 {
            return Ok(());
        }
        self.artwork.id = id;
        let source = self.playback_key.as_deref();
        let key = source.map(|source| {
            format!(
                "{}:{}:{}:{}:{}:{}:{}",
                source.len(),
                source,
                id,
                self.playing.album.len(),
                self.playing.album,
                self.playing.artist.len(),
                self.playing.artist
            )
        });
        self.artwork.key = key;
        if let Some(key) = &self.artwork.key {
            self.artwork.cache.read(key, self.artwork.revision, id, ui);
        } else {
            self.fetch_cover(id, self.artwork.revision)?;
        }
        self.artwork.pending = true;
        Ok(())
    }
    pub(super) fn fetch_cover(&mut self, id: i64, epoch: u64) -> Result<()> {
        self.request(
            Kind::Thumbnail(id, epoch),
            |c, done| {
                c.artwork.library.as_ref().expect("artwork library").thumbnail(c.core(), id, done)
            },
            Payload::Image,
        )?;
        Ok(())
    }
}
