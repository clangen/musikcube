use super::*;
use ::musikcore::{IndexerEvent, PlaybackEvent};

/* one batch per dispatch. completions and notifications can describe the same
write. decide which requests to issue only after applying both. */
#[derive(Default)]
pub(super) struct DataRefresh {
    pub(super) playback: bool,
    pub(super) playlists: bool,
    queue: bool,
    queue_metadata: bool,
    playlist_rows: Option<i64>,
    index_progress: Option<Tab>,
    index_finished: Option<Tab>,
}

impl DataRefresh {
    pub(super) fn collect_playback(&mut self, playback: &::musikcore::Playback) {
        self.queue |= playback.take_queue_changed();
        for event in playback.take_events() {
            self.playback = true;
            self.queue |= matches!(event, PlaybackEvent::Track | PlaybackEvent::Target);
        }
    }

    pub(super) fn playlist_changed(&mut self, id: i64, page: View) {
        /* a smart rule edit can also change the name or owner. */
        self.playlists = true;
        if page == View::Playlist(id) {
            self.playlist_rows = Some(id);
        }
    }

    pub(super) fn index_changed(&mut self, id: u64, event: IndexerEvent, bound: Tab) {
        let tab = Tab::Local(id);
        match event {
            IndexerEvent::Finished(_) | IndexerEvent::Cancelled(_) | IndexerEvent::Failed(_) => {
                /* a local queue can contain tracks from background libraries. */
                self.queue_metadata = true;
                if tab == bound {
                    self.index_finished = Some(tab);
                }
            }
            IndexerEvent::Progress(_) if tab == bound => self.index_progress = Some(tab),
            _ => {}
        }
    }
}

impl Library {
    pub(super) fn apply_data_refresh(
        &mut self,
        changes: DataRefresh,
        allow_track_refresh: bool,
    ) -> Result<()> {
        if changes.playback {
            self.update_player();
            self.update_cover()?;
        }

        let bound = self.connections.bound;
        let finished = changes.index_finished == Some(bound);
        if finished {
            /* newly indexed names may match a filter that previously returned no keys. */
            for category in &mut self.browse.categories {
                category.matching_keys = None;
            }
            self.refresh_lists()?;
        } else if changes.playlists {
            self.refresh_playlists()?;
        }

        if self.browse.page == View::Queue {
            let revision = self.browse.revision;
            if changes.queue || (changes.playback && self.queue_snapshot.is_none()) {
                self.refresh_queue()?;
            }
            /* a changed queue already has new pages and totals. */
            if changes.queue_metadata
                && self.browse.revision == revision
                && self.window.tracks.is_some()
                && !matches!(bound, Tab::Remote(id) if self.controls_server(id))
            {
                self.cancel_reads(Kind::metadata_read);
                self.invalidate_metadata();
                self.restart_summary();
            }
            return Ok(());
        }

        if finished {
            self.invalidate_metadata();
            self.refresh()?;
        } else if changes.index_progress == Some(bound)
            && self.unfiltered_library_ready()
            && !self.categories_loading()
        {
            if allow_track_refresh {
                self.invalidate_metadata();
                self.cancel_query();
                self.search_tracks(Kind::ScanProgress)?;
            }
            /* a selected track pins the rows without filtering categories. */
            self.refresh_categories()?;
        } else if changes.playlist_rows.map(View::Playlist) == Some(self.browse.page) {
            self.refresh()?;
        }
        Ok(())
    }

    fn invalidate_metadata(&mut self) {
        for row in self.window.rows.values_mut() {
            row.stale = true;
        }
    }
}
