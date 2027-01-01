use super::*;

impl Library {
    #[cfg(feature = "checks")]
    pub fn dispatch(&mut self, ui: &egui::Context) -> Result<()> {
        self.dispatch_events(ui, true)
    }

    pub fn dispatch_events(&mut self, ui: &egui::Context, allow_track_refresh: bool) -> Result<()> {
        self.musikcore.dispatch()?;
        self.activity.collect(self.core().take_logs());
        let mut notifications = Vec::new();
        for event in self.events.take_events() {
            notifications.push(match event {
                ::musikcore::ContextEvent::LibraryChanged {
                    ..
                } => Event::Library,
                ::musikcore::ContextEvent::PlaylistChanged {
                    event,
                    id,
                } => Event::Playlist(event, id),
                ::musikcore::ContextEvent::EqualizerChanged => Event::Playback,
            });
        }
        if !self.playback()?.borrow().take_events().is_empty() {
            notifications.push(Event::Playback);
        }
        if self.playback()?.borrow().take_queue_changed() {
            notifications.push(Event::Queue);
        }
        for (&id, local) in &self.locals {
            if let Ok(local) = local {
                notifications.extend(
                    local.indexer.take_events().into_iter().map(|event| Event::Index(id, event)),
                );
            }
        }
        self.requests.inbox.borrow_mut().extend(notifications);

        while let Some(ready) = self.artwork.cache.poll() {
            if ready.epoch != self.artwork.revision || ready.cover != self.artwork.id {
                continue;
            }
            if let Some(image) = ready.image {
                #[cfg(feature = "checks")]
                {
                    self.artwork.cached = ready.cached;
                }
                self.artwork.pending = false;
                self.artwork.texture = Some(ui.load_texture(
                    format!("cover-{}-{}", ready.epoch, ready.cover),
                    image,
                    egui::TextureOptions::LINEAR,
                ));
            } else if ready.cached {
                self.fetch_cover(ready.cover, ready.epoch)?;
            } else {
                self.artwork.pending = false;
            }
        }
        let events = std::mem::take(&mut *self.requests.inbox.borrow_mut());
        let mut playback = false;
        let mut queue = false;
        let mut playlists = false;
        let mut playlist_tracks = false;
        let mut index_progress = None;
        let mut index_finished = None;
        for event in events {
            match event {
                Event::Playback => playback = true,
                Event::Library => {}
                Event::Remote(id, ticket, error) => self.remote_changed(id, ticket, error)?,
                Event::Queue => queue = true,
                Event::Playlist(event, id) => {
                    // A smart rule edit can also change the name or owner.
                    playlists = true;
                    playlist_tracks |= event == ::musikcore::PlaylistEvent::ContentsChanged
                        && self.browse.page == View::Playlist(id);
                }
                Event::Index(id, event) => {
                    if let ::musikcore::IndexerEvent::Failed(error) = event {
                        self.report(
                            format!("{} scan failed: {error:?}", self.settings().title(id)),
                            true,
                            false,
                        );
                    }
                    // Background tabs keep their count without refreshing the visible results.
                    let Some(Ok(local)) = self.locals.get_mut(&id) else {
                        continue;
                    };
                    local.scan_updates = match event {
                        ::musikcore::IndexerEvent::Started(n)
                        | ::musikcore::IndexerEvent::Progress(n) => Some(n),
                        ::musikcore::IndexerEvent::Finished(_)
                        | ::musikcore::IndexerEvent::Cancelled(_)
                        | ::musikcore::IndexerEvent::Failed(_) => None,
                        ::musikcore::IndexerEvent::Unknown(..) => continue,
                    };
                    if self.connections.bound == Tab::Local(id) {
                        if local.scan_updates.is_none() {
                            index_finished = Some(id);
                        } else if matches!(event, ::musikcore::IndexerEvent::Progress(_)) {
                            index_progress = Some(id);
                        }
                    }
                }
                Event::Completion(c) => {
                    if self.requests.active.remove(&c.ticket).is_none() {
                        continue;
                    }
                    /* the current cover follows playback across tab switches.
                    its own revision rejects outdated artwork. */
                    if c.source != self.requests.source_revision
                        && !matches!(c.kind, Kind::CoverId(_) | Kind::Thumbnail(..))
                    {
                        /* a write can complete after switching tabs, even after
                        switching back. only its originating library can accept the ID. */
                        if matches!(c.kind, Kind::Write(_)) {
                            match c.result {
                                Ok(change) => {
                                    if self.apply_sidebar_edit(change)? {
                                        playlists = true;
                                    }
                                }
                                Err(error) => self.activity.append(&error),
                            }
                        }
                        continue;
                    }
                    if matches!(
                        c.kind,
                        Kind::Search(_)
                            | Kind::Category(..)
                            | Kind::CategoryNames(..)
                            | Kind::RevealCategoryName(_)
                            | Kind::RevealCategoryAnchor(..)
                            | Kind::Page(_)
                            | Kind::Summary { .. }
                    ) && c.query != self.requests.generation
                    {
                        continue;
                    }
                    if matches!(c.kind, Kind::Playlists)
                        && c.ticket != self.requests.playlist_ticket
                    {
                        continue;
                    }
                    let payload = match c.result {
                        Ok(payload) => payload,
                        Err(error) => {
                            match c.kind {
                                Kind::Category(index, offset) => {
                                    self.browse.categories[index].failed_pages.insert(offset);
                                }
                                Kind::Page(offset) => {
                                    self.window.pending_pages.remove(&offset);
                                    self.window.failed_pages.insert(offset);
                                }
                                Kind::CategoryNames(field, _) => {
                                    self.browse.categories[field].matching_keys = None;
                                    self.cancel_query();
                                    self.browse.searching = false;
                                }
                                Kind::Search(_) => {
                                    self.cancel_query();
                                    self.browse.searching = false;
                                }
                                Kind::Sources => self.browse.sources_loading = false,
                                Kind::Thumbnail(_, epoch) if epoch == self.artwork.revision => {
                                    self.artwork.pending = false
                                }
                                _ => {}
                            }
                            if matches!(
                                c.kind,
                                Kind::QueuePlaylist
                                    | Kind::Summary { .. }
                                    | Kind::CategoryAction(
                                        CategoryAction::Play | CategoryAction::Queue(_),
                                        _
                                    )
                            ) {
                                self.activity.append(&error);
                            } else if !matches!(c.kind, Kind::Thumbnail(..) | Kind::CoverId(_)) {
                                /* native completion errors identify the action;
                                adding another prefix hides the useful failure detail. */
                                self.report(error, true, false);
                            }
                            continue;
                        }
                    };
                    match (c.kind, payload) {
                        (Kind::Sources, Payload::Sources(sources)) => {
                            self.browse.sources = sources;
                            self.browse.sources_loading = false;
                        }
                        (Kind::Search(part), Payload::Tracks(tracks)) => {
                            /* keep a selection made while a scan refresh was in flight. */
                            if std::mem::take(&mut self.requests.refreshing_index)
                                && !allow_track_refresh
                            {
                                self.requests.parts.clear();
                                self.browse.searching = false;
                                continue;
                            }
                            if let Some(slot) = self.requests.parts.get_mut(&part) {
                                *slot = Some(tracks.ids().collect());
                                self.finish_search()?;
                            }
                        }
                        (Kind::CategoryNames(field, offset), Payload::Choices(page)) => {
                            if page.total > ::musikcore::MAX_FILTER_SELECTIONS
                                || (page.entries.is_empty() && offset < page.total)
                            {
                                self.browse.categories[field].matching_keys = None;
                                self.cancel_query();
                                self.browse.searching = false;
                                self.report("Category filter returned too many matches or changed. Refine the filter and try again.", true, false);
                                continue;
                            }
                            let next = offset + page.entries.len();
                            let keys = self.browse.categories[field]
                                .matching_keys
                                .as_mut()
                                .expect("pending category filter");
                            keys.extend(page.entries.iter().map(|entry| entry.key));
                            if next < page.total {
                                self.request_category_names(field, next)?;
                            } else if !self
                                .requests
                                .active
                                .values()
                                .any(|(_, kind)| matches!(kind, Kind::CategoryNames(..)))
                            {
                                self.refresh()?;
                            }
                        }
                        (Kind::QueuePlaylist, Payload::Tracks(tracks)) => {
                            if !tracks.is_empty() && self.playback_ready() {
                                let result =
                                    self.insert(&tracks, ::musikcore::InsertPosition::Append);
                                self.playback_action(result);
                            }
                        }
                        (Kind::CategoryAction(action, descending), Payload::Tracks(tracks)) => {
                            let mut ids: Vec<_> = tracks.ids().collect();
                            if descending {
                                ids.reverse();
                            }
                            if !ids.is_empty() {
                                if let CategoryAction::Append(playlist) = action {
                                    let result = self.append_tracks(playlist, &ids, false);
                                    self.action(result);
                                } else {
                                    let result = self.make_result(&ids).and_then(|tracks| {
                                        if let CategoryAction::Queue(position) = action {
                                            self.insert(&tracks, position)
                                        } else {
                                            self.play_result(&tracks)
                                        }
                                    });
                                    self.playback_action(result);
                                }
                            }
                        }
                        (Kind::RevealCategoryName(field), Payload::Choices(page)) => {
                            let name =
                                [&self.playing.genre, &self.playing.artist, &self.playing.album]
                                    [field];
                            if let Some(entry) = page
                                .entries
                                .iter()
                                .find(|entry| entry.value.eq_ignore_ascii_case(name))
                            {
                                self.request(
                                    Kind::RevealCategoryAnchor(
                                        field,
                                        Choice {
                                            id: entry.key,
                                            name: entry.value.clone(),
                                        },
                                    ),
                                    |c, done| {
                                        let mut query = ::musikcore::RelatedCategoriesQuery::new(
                                            CATEGORY_FIELDS[field],
                                        );
                                        query.anchor_key = Some(entry.key);
                                        query.limit = 1;
                                        c.library().get_related_categories(c.core(), &query, done)
                                    },
                                    Payload::Choices,
                                )?;
                            } else {
                                self.browse.pending_category_reveal[field] = None;
                            }
                        }
                        (Kind::RevealCategoryAnchor(field, choice), Payload::Choices(page)) => {
                            self.browse.pending_category_reveal[field] = None;
                            let category = &mut self.browse.categories[field];
                            if let Some(row) =
                                page.anchor_index.filter(|_| category.total == page.total)
                            {
                                category.choices.entry(row).or_insert(choice);
                            }
                            self.browse.category_scroll[field] = page.anchor_index;
                        }
                        (Kind::Category(index, offset), Payload::Choices(page)) => {
                            if offset == 0 && page.anchor_index.is_some() {
                                self.browse.category_scroll[index] = page.anchor_index;
                            }
                            let choices = page
                                .entries
                                .into_iter()
                                .map(|value| Choice {
                                    id: value.key,
                                    name: value.value,
                                })
                                .collect();
                            match self.browse.categories[index]
                                .apply_page(offset, page.total, choices)
                            {
                                model::CategoryPageUpdate::Applied => {
                                    self.reveal_category_from_page(index)
                                }
                                model::CategoryPageUpdate::Changed => {
                                    // Each page observes a fresh snapshot. Restart on detected shifts.
                                    self.refresh()?;
                                }
                                model::CategoryPageUpdate::Empty => {
                                    self.report("Category page returned no results before its advertised end.", true, false);
                                }
                            }
                        }
                        (Kind::Playlists, Payload::Playlists(mut choices)) => {
                            /* scoped local reads replace globals and the active branch. an
                            owner change must also remove the old copy of the same ID. */
                            if !self.using_remote()
                                && let Some(scope) = &self.browse.source
                            {
                                let seen: HashSet<_> =
                                    choices.iter().map(|p| p.id.as_raw()).collect();
                                choices.extend(
                                    Rc::make_mut(&mut self.browse.playlists).drain(..).filter(
                                        |p| {
                                            p.source.as_ref().is_some_and(|owner| owner != scope)
                                                && !seen.contains(&p.id.as_raw())
                                        },
                                    ),
                                );
                            }
                            self.browse.playlists = Rc::new(choices);
                            self.browse.sort_playlists();
                            self.browse.sync_playlist_selection();
                            if let View::Playlist(id) = self.browse.page
                                && !self.browse.playlists.iter().any(|p| p.id.as_raw() == id)
                            {
                                self.navigate(View::Library)?;
                            }
                        }
                        (
                            Kind::Summary {
                                revision,
                                offset,
                                mut seconds,
                                mut bytes,
                            },
                            Payload::Rows(page),
                        ) => {
                            if revision != self.browse.revision
                                || page.is_empty()
                                || self.count() == 0
                            {
                                continue;
                            }
                            for row in page.rows() {
                                let field = |i| row.get(i).ok().flatten().unwrap_or_default();
                                seconds += field(0).parse::<f64>().unwrap_or_default();
                                bytes = bytes.saturating_add(field(1).parse().unwrap_or_default());
                            }
                            let next = offset + page.len();
                            if next < self.count() {
                                self.read_summary(next, seconds, bytes);
                            } else {
                                self.window.summary = Some((seconds, bytes));
                            }
                        }
                        (Kind::Page(offset), Payload::Rows(page)) => {
                            if self.window.pending_pages.remove(&offset) != Some(c.ticket) {
                                continue;
                            }
                            let queue = self.browse.page == View::Queue;
                            for (i, row) in page.rows().enumerate() {
                                let text = |field| {
                                    row.get(field)
                                        .map(|s| s.unwrap_or_default().to_owned())
                                        .map_err(|e| e.to_string())
                                };
                                let (name, offline) = self.queue_library(offset + i);
                                let unavailable = offline
                                    || queue
                                        && (0..5).all(|field| matches!(row.get(field), Ok(None)));
                                let value = Row {
                                    library_name: name.map(str::to_owned),
                                    unavailable,
                                    id: row.id(),
                                    source_id: text(4)?.parse::<i32>().ok().filter(|id| *id >= 0),
                                    title: text(0)?,
                                    artist: text(1)?,
                                    album: text(2)?,
                                    duration: text(3)?.parse().unwrap_or(0.0),
                                    genre: String::new(),
                                };
                                self.window.dirty_rows.remove(&value.id);
                                self.window.rows.insert(offset + i, value);
                            }
                        }
                        (Kind::Write(message), change) => {
                            self.apply_sidebar_edit(change)?;
                            if !message.is_empty() {
                                self.report(message, false, true);
                            }
                            // Older servers send only the write completion.
                            playlists = true;
                            playlist_tracks = true;
                        }
                        (Kind::CoverId(epoch), Payload::CoverId(id)) => {
                            if epoch != self.artwork.revision {
                                continue;
                            }
                            self.request_cover(ui, id)?;
                        }
                        (Kind::Thumbnail(id, epoch), Payload::Image(bytes)) => {
                            if id != self.artwork.id || epoch != self.artwork.revision {
                                continue;
                            }
                            if let Some(key) = &self.artwork.key {
                                self.artwork.cache.store(key, epoch, id, bytes, ui);
                            } else {
                                self.artwork.cache.store(
                                    &format!("uncached:{epoch}:{id}"),
                                    epoch,
                                    id,
                                    bytes,
                                    ui,
                                );
                            }
                        }
                        _ => {}
                    }
                }
            }
        }
        if playback {
            self.update_player();
            self.update_cover()?;
        }
        if (queue || playback) && self.browse.page == View::Queue {
            self.refresh_queue()?;
        }
        if playlists {
            self.refresh_playlists()?;
            if playlist_tracks && matches!(self.browse.page, View::Playlist(_)) {
                self.refresh()?;
            }
        }
        /* coalesce committed batches in this dispatch. the final refresh also
        reconciles filtered views and playlists after a cancellation or failure. */
        if let Tab::Local(id) = self.connections.bound {
            let finished = index_finished == Some(id);
            let progress = index_progress == Some(id)
                && self.unfiltered_library_ready()
                && !self.categories_loading();
            if finished {
                self.refresh_lists()?;
            }
            if (finished || (progress && allow_track_refresh)) && self.browse.page != View::Queue {
                self.window.dirty_rows.extend(self.window.rows.values().map(|row| row.id));
                self.refresh()?;
                self.requests.refreshing_index = !finished;
            } else if progress {
                /* a selected track holds the list in place without filtering categories. */
                self.refresh_categories()?;
            }
        }
        let now = Instant::now();
        if self.notice.as_ref().and_then(|n| n.expires).is_some_and(|expiry| now >= expiry) {
            self.notice = None;
        }
        if let Some(expiry) = self.notice.as_ref().and_then(|n| n.expires) {
            ui.request_repaint_after(expiry.saturating_duration_since(now));
        }
        Ok(())
    }
}
