use super::*;

impl Library {
    pub fn navigate(&mut self, page: View) -> Result<()> {
        if page == View::Queue && self.browse.source.is_some() {
            self.set_scope(None)?;
        }
        if self.browse.page != page {
            self.browse.page = page;
            self.window.tracks = None;
            self.window.ids.clear();
            self.window.rows.clear();
            self.browse.revision += 1;
            self.window.viewport = Viewport::default();
        }
        self.refresh()
    }
    /* choices form a chain: replacing an earlier choice retires its descendants,
    while choosing any All entry starts over, including the text search. */
    pub fn select_category(&mut self, field: usize, choice: Option<Choice>) {
        self.select_category_with_modifiers(field, choice, false, false);
    }
    pub fn select_category_with_modifiers(
        &mut self,
        field: usize,
        choice: Option<Choice>,
        extend: bool,
        toggle: bool,
    ) -> bool {
        let Some(choice) = choice else {
            self.reset_library_filters();
            return true;
        };
        if !extend && !toggle && self.browse.categories[field].selected == vec![choice.clone()] {
            return false;
        }
        if !self.browse.categories[field].select(choice, extend, toggle) {
            self.report("Some categories in that selection have not loaded yet. Scroll through the range first.", true, false);
            return false;
        }
        self.retire_category_descendants(field);
        if self.browse.categories[field].active() {
            self.browse.category_order.push(field);
        }
        true
    }
    pub fn reset_library_filters(&mut self) {
        self.clear_category_filters();
        self.browse.filter.clear();
    }
    pub fn open_unfiltered_library(&mut self) -> Result<()> {
        self.reset_library_filters();
        if self.browse.source.is_some() && self.browse.page != View::Queue {
            return self.select_library_source(None);
        }
        self.select_library_source(None)?;
        self.navigate(View::Library)
    }
    pub fn unfiltered_library_ready(&self) -> bool {
        self.browse.page == View::Library
            && !self.browse.searching
            && self.browse.source.is_none()
            && self.browse.filter.is_empty()
            && self.browse.categories.iter().all(|category| !category.active())
    }
    pub fn clear_category_filters(&mut self) {
        self.browse.category_order.clear();
        for category in &mut self.browse.categories {
            category.selected.clear();
            category.name_filter.clear();
            category.matching_keys = None;
            category.anchor = None;
        }
    }
    pub(super) fn retire_category_descendants(&mut self, field: usize) {
        let position = self.category_rank(field).unwrap_or(self.browse.category_order.len());
        for descendant in self.browse.category_order.drain(position..) {
            if descendant != field {
                self.browse.categories[descendant].selected.clear();
                self.browse.categories[descendant].name_filter.clear();
                self.browse.categories[descendant].matching_keys = None;
            }
        }
    }
    pub fn filter_category(&mut self, field: usize, text: String) {
        /* another keystroke can arrive after an old completion is queued but
        before the debounce starts its replacement. retire that work before
        clearing the filter state it would otherwise try to update. */
        self.cancel_query();
        self.retire_category_descendants(field);
        let category = &mut self.browse.categories[field];
        category.selected.clear();
        category.name_filter = text;
        category.matching_keys = None;
        if category.active() {
            self.browse.category_order.push(field);
        }
    }
    pub(super) fn selections(&self, fields: &[usize]) -> Vec<(usize, i64)> {
        fields
            .iter()
            .flat_map(|field| {
                self.browse.categories[*field].keys().into_iter().map(move |key| (*field, key))
            })
            .collect()
    }
    pub(super) fn category_matches_nothing(&self) -> bool {
        self.browse.categories.iter().any(|category| {
            !category.name_filter.is_empty()
                && category.selected.is_empty()
                && category.matching_keys.as_ref().is_some_and(Vec::is_empty)
        })
    }
    pub fn category_query(&self) -> Result<CategoryQuery> {
        if self
            .browse
            .categories
            .iter()
            .any(|category| !category.name_filter.is_empty() && category.matching_keys.is_none())
            || self
                .requests
                .active
                .values()
                .any(|(_, kind)| matches!(kind, Kind::CategoryNames(..)))
        {
            return Err("Wait for the category filter to finish.".into());
        }
        Ok(CategoryQuery {
            text: self.browse.filter.clone(),
            selections: self.selections(&[0, 1, 2]),
            sort: self.browse.order,
            descending: self.browse.descending,
            empty: self.category_matches_nothing(),
        })
    }
    pub fn run_category(&mut self, query: CategoryQuery, action: CategoryAction) -> Result<()> {
        if query.empty {
            return Ok(());
        }
        let selections: Vec<_> = query
            .selections
            .iter()
            .map(|(field, key)| ::musikcore::CategorySelection::new(CATEGORY_FIELDS[*field], *key))
            .collect();
        self.request(
            Kind::CategoryAction(action, query.descending),
            |c, done| {
                c.library().search(
                    c.core(),
                    ::musikcore::Search {
                        filter: ::musikcore::LibraryFilter {
                            track_filter: &query.text,
                            selections: &selections,
                            ..Default::default()
                        },
                        sort: query.sort,
                    },
                    done,
                )
            },
            Payload::Tracks,
        )?;
        Ok(())
    }

    pub fn category_rank(&self, field: usize) -> Option<usize> {
        self.browse.category_order.iter().position(|i| *i == field)
    }
    /* a selected list depends only on earlier choices. an unselected list sees
    the whole chain, allowing any category to become the next filtering step. */
    pub(super) fn category_predecessors(&self, field: usize) -> &[usize] {
        &self.browse.category_order
            [..self.category_rank(field).unwrap_or(self.browse.category_order.len())]
    }
    pub fn refresh(&mut self) -> Result<()> {
        self.browse.category_order.retain(|i| self.browse.categories[*i].active());
        for i in 0..self.browse.categories.len() {
            if self.browse.categories[i].active() && !self.browse.category_order.contains(&i) {
                self.browse.category_order.push(i);
            }
        }
        self.cancel_query();
        if self.browse.page == View::Library {
            let unresolved: Vec<_> = (0..3)
                .filter(|i| {
                    !self.browse.categories[*i].name_filter.is_empty()
                        && self.browse.categories[*i].matching_keys.is_none()
                })
                .collect();
            if !unresolved.is_empty() {
                self.browse.searching = true;
                for field in unresolved {
                    self.browse.categories[field].matching_keys = Some(Vec::new());
                    self.request_category_names(field, 0)?;
                }
                return Ok(());
            }
        }
        if self.browse.page == View::Library && self.category_matches_nothing() {
            let empty = self.make_result(&[])?;
            self.adopt(empty);
            for category in &mut self.browse.categories {
                category.apply_page(0, 0, Vec::new());
            }
            self.browse.searching = false;
            return Ok(());
        }
        match self.browse.page {
            View::Queue => {
                self.browse.searching = false;
                self.refresh_queue()?;
            }
            View::Playlist(id) => {
                let playlist = self.playlist_id(id)?;
                self.browse.searching = true;
                self.requests.parts.insert(0, None);
                self.request(
                    Kind::Search(0),
                    |c, done| c.library().playlist(c.core(), &playlist, done),
                    Payload::Tracks,
                )?;
            }
            View::Library => {
                self.browse.searching = true;
                let text = self.browse.filter.trim().to_owned();
                let keys = self.selections(&[0, 1, 2]);
                let selections: Vec<_> = keys
                    .iter()
                    .map(|(field, key)| {
                        ::musikcore::CategorySelection::new(CATEGORY_FIELDS[*field], *key)
                    })
                    .collect();
                self.requests.parts.insert(0, None);
                self.request(
                    Kind::Search(0),
                    |c, done| {
                        c.library().search(
                            c.core(),
                            ::musikcore::Search {
                                filter: ::musikcore::LibraryFilter {
                                    track_filter: &text,
                                    selections: &selections,
                                    ..Default::default()
                                },
                                sort: c.browse.order,
                            },
                            done,
                        )
                    },
                    Payload::Tracks,
                )?;
                self.refresh_categories()?;
            }
        }
        Ok(())
    }

    pub(super) fn refresh_categories(&mut self) -> Result<()> {
        for field in 0..self.browse.categories.len() {
            self.request_category_page(field, 0)?;
        }
        Ok(())
    }

    pub(super) fn request_category_names(&mut self, field: usize, offset: usize) -> Result<()> {
        self.request(
            Kind::CategoryNames(field, offset),
            |c, done| {
                let mut query = ::musikcore::CategoryNameQuery::new(CATEGORY_FIELDS[field]);
                query.name_filter = &c.browse.categories[field].name_filter;
                query.offset = offset;
                query.limit = 1000;
                c.library().filter_categories_by_name(c.core(), &query, done)
            },
            Payload::Choices,
        )?;
        Ok(())
    }
    pub(super) fn request_category_page(&mut self, field: usize, offset: usize) -> Result<()> {
        let keys = self.selections(self.category_predecessors(field));
        let selections: Vec<_> = keys
            .iter()
            .map(|(field, key)| ::musikcore::CategorySelection::new(CATEGORY_FIELDS[*field], *key))
            .collect();
        let text = self.browse.filter.trim().to_owned();
        let anchor = self.browse.categories[field].selected.first().map(|choice| choice.id);
        self.request(
            Kind::Category(field, offset),
            |view, done| {
                let mut query = ::musikcore::RelatedCategoriesQuery::new(CATEGORY_FIELDS[field]);
                query.filter = ::musikcore::LibraryFilter {
                    track_filter: &text,
                    selections: &selections,
                    ..Default::default()
                };
                query.name_filter = &view.browse.categories[field].name_filter;
                query.anchor_key = anchor;
                query.offset = offset;
                query.limit = CATEGORY_PAGE_SIZE;
                view.library().get_related_categories(view.core(), &query, done)
            },
            Payload::Choices,
        )?;
        Ok(())
    }

    pub fn reveal_playing_categories(&mut self) -> Result<()> {
        for (field, name) in
            [self.playing.genre.clone(), self.playing.artist.clone(), self.playing.album.clone()]
                .into_iter()
                .enumerate()
        {
            if name.is_empty() {
                continue;
            }
            if !self.category_initial_loading(field)
                && let Some((&row, _)) = self.browse.categories[field]
                    .choices
                    .iter()
                    .find(|(_, choice)| choice.name.eq_ignore_ascii_case(&name))
            {
                self.browse.category_scroll[field] = Some(row);
                continue;
            }
            let mut pattern = String::from("^");
            for ch in name.chars() {
                if r"\.^$|()[]{}*+?".contains(ch) {
                    pattern.push('\\');
                }
                pattern.push(ch);
            }
            pattern.push('$');
            self.request(
                Kind::RevealCategoryName(field),
                |c, done| {
                    let mut query = ::musikcore::CategoryNameQuery::new(CATEGORY_FIELDS[field]);
                    query.name_filter = &pattern;
                    query.name_match_mode = ::musikcore::SearchMode::Regex;
                    c.library().filter_categories_by_name(c.core(), &query, done)
                },
                Payload::Choices,
            )?;
            self.browse.pending_category_reveal[field] = Some(name);
        }
        Ok(())
    }

    pub(super) fn reveal_category_from_page(&mut self, field: usize) {
        let Some(name) = &self.browse.pending_category_reveal[field] else {
            return;
        };
        let Some((&row, _)) = self.browse.categories[field]
            .choices
            .iter()
            .find(|(_, choice)| choice.name.eq_ignore_ascii_case(name))
        else {
            return;
        };
        self.browse.pending_category_reveal[field] = None;
        self.browse.category_scroll[field] = Some(row);
        let redundant: Vec<_> = self.requests.active.iter().filter_map(|(ticket, (_, kind))| {
            matches!(kind, Kind::RevealCategoryName(index) | Kind::RevealCategoryAnchor(index, _) if *index == field)
                .then_some(*ticket)
        }).collect();
        for ticket in redundant {
            if let Some((request, _)) = self.requests.active.remove(&ticket) {
                let _ = request.cancel();
            }
        }
    }
    pub fn category_initial_loading(&self, field: usize) -> bool {
        self.requests
            .active
            .values()
            .any(|(_, kind)| matches!(kind, Kind::Category(index, 0) if *index == field))
    }

    /// Load missing pages in the visible range, including jumps to distant rows.
    pub fn category_viewport(&mut self, field: usize, rows: Range<usize>) -> Result<()> {
        if self.browse.page != View::Library || field >= self.browse.categories.len() {
            return Ok(());
        }
        let pending: Vec<_> = self
            .requests
            .active
            .values()
            .filter_map(|(_, kind)| {
                if let Kind::Category(index, offset) = kind
                    && *index == field
                {
                    Some(*offset)
                } else {
                    None
                }
            })
            .collect();
        /* the first page establishes the refreshed total before later pages can be admitted. */
        if pending.contains(&0) || pending.len() >= 2 {
            return Ok(());
        }
        let offsets: Vec<_> = self.browse.categories[field]
            .missing_pages(rows)
            .into_iter()
            .filter(|offset| !pending.contains(offset))
            .take(2 - pending.len())
            .collect();
        for offset in offsets {
            if let Err(error) = self.request_category_page(field, offset) {
                self.browse.categories[field].failed_pages.insert(offset);
                return Err(error);
            }
        }
        Ok(())
    }

    pub fn retry_category_page(&mut self, field: usize, offset: usize) -> Result<()> {
        let Some(category) = self.browse.categories.get_mut(field) else {
            return Ok(());
        };
        if !category.failed_pages.remove(&offset) {
            return Ok(());
        }
        if let Err(error) = self.request_category_page(field, offset) {
            self.browse.categories[field].failed_pages.insert(offset);
            return Err(error);
        }
        Ok(())
    }

    pub fn category_loading(&self, field: usize) -> bool {
        self.requests
            .active
            .values()
            .any(|(_, kind)| matches!(kind, Kind::Category(index, _) if *index == field))
    }

    pub(super) fn finish_search(&mut self) -> Result<()> {
        if self.requests.parts.is_empty() || self.requests.parts.values().any(Option::is_none) {
            return Ok(());
        }
        let mut parts = std::mem::take(&mut self.requests.parts);
        let ids = parts.remove(&0).flatten().unwrap_or_default();
        let categories: [Option<Vec<i64>>; 3] =
            std::array::from_fn(|i| parts.remove(&(i + 1)).flatten());
        let constraints = categories.iter().flatten().cloned().collect::<Vec<_>>();
        let visible = model::intersect(
            ids.clone(),
            &constraints,
            self.browse.page == View::Library && self.browse.descending,
        );
        let tracks = self.make_result(&visible)?;
        self.adopt(tracks);
        self.browse.searching = false;
        Ok(())
    }
    pub(super) fn make_result(&self, ids: &[i64]) -> Result<Tracks> {
        self.library().make_tracks(ids).map_err(|error| error.to_string())
    }

    pub(super) fn adopt(&mut self, tracks: Tracks) {
        let ids = tracks.ids().collect::<Vec<_>>();
        for (_, ticket) in std::mem::take(&mut self.window.pending_pages) {
            if let Some((id, _)) = self.requests.active.remove(&ticket) {
                let _ = id.cancel();
            }
        }
        // refresh_queue already filters out position-only changes. A new revision
        // can have identical IDs but different libraries or availability.
        if self.browse.page == View::Queue {
            self.window.failed_pages.clear();
            self.window.dirty_rows.clear();
        }
        let same_source = self.browse.page != View::Queue
            && self.window.tracks.as_ref().is_some_and(|old| {
                let origin = |list: &Tracks| list.track(0).and_then(|track| track.library()).ok();
                matches!((origin(old), origin(&tracks)), (Some(a), Some(b)) if a.same_library(&b))
            });
        if !same_source {
            self.window.rows.clear();
        }
        if !same_source || ids != self.window.ids {
            /* carry metadata by identity across a reorder; positional caches cannot
            be reused directly because duplicates and moved rows have new indices. */
            let cache: HashMap<_, _> =
                self.window.rows.values().map(|row| (row.id, row.clone())).collect();
            self.window.rows = ids
                .iter()
                .enumerate()
                .filter_map(|(i, id)| cache.get(id).map(|row| (i, row.clone())))
                .collect();
            self.window.ids = ids;
            self.browse.revision += 1;
        }
        self.window.tracks = Some(tracks);
        self.window.summary = None;
        if self.count() > 0 {
            self.read_summary(0, 0., 0);
        }
    }

    /* page just the two summary fields independently of the visible row cache.
    a missing summary still leaves the track count available. */
    pub(super) fn read_summary(&mut self, offset: usize, seconds: f64, bytes: u64) {
        let result = self.request(
            Kind::Summary {
                revision: self.browse.revision,
                offset,
                seconds,
                bytes,
            },
            |c, done| {
                c.window.tracks.as_ref().expect("track selection").read(
                    c.core(),
                    ::musikcore::TrackRange {
                        offset,
                        limit: 512,
                        fields: &[track_fields::DURATION, track_fields::FILESIZE],
                    },
                    done,
                )
            },
            Payload::Rows,
        );
        if let Err(error) = result {
            self.activity.append(&error);
        }
    }
    pub fn refresh_lists(&mut self) -> Result<()> {
        self.browse.sources_loading = true;
        self.request(
            Kind::Sources,
            |c, done| c.library().sources(c.core(), done),
            Payload::Sources,
        )?;
        self.refresh_playlists()
    }

    fn set_scope(&mut self, source: Option<::musikcore::SourceId>) -> Result<()> {
        self.library()
            .set_scope(&::musikcore::LibraryScope {
                sources: source.clone().map(|id| vec![id]),
            })
            .map_err(|error| error.to_string())?;
        self.browse.source = source;
        /* the library identity stays the same. retire browsing requests through
        their query generation, preserving queue and artwork deliveries. */
        self.browse.categories = Default::default();
        self.browse.category_order.clear();
        if !self.using_remote() {
            self.refresh_playlists()?;
        }
        Ok(())
    }

    pub fn select_library_source(&mut self, source: Option<::musikcore::SourceId>) -> Result<()> {
        if self.browse.source == source {
            return Ok(());
        }
        self.set_scope(source)?;
        if self.browse.page != View::Queue {
            self.browse.source_changed = true;
            self.window.viewport = Viewport::default();
            self.browse.page = View::Library;
            self.window.tracks = None;
            self.window.ids.clear();
            self.window.rows.clear();
            self.refresh()?;
        } else {
            self.cancel_query();
        }
        Ok(())
    }
    pub(super) fn refresh_playlists(&mut self) -> Result<()> {
        self.requests.playlist_ticket = self.request(
            Kind::Playlists,
            |c, done| {
                if c.using_remote() {
                    c.remote_playlist_view()?.playlists(c.core(), done)
                } else {
                    c.library().playlists(c.core(), done)
                }
            },
            Payload::Playlists,
        )?;
        Ok(())
    }
}
