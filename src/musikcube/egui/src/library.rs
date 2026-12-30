mod browse;
mod connections;
mod dispatch;
mod playback;
mod playlists;

/* coordinate typed requests and presentation caches on the UI thread. the
binding layer owns native callbacks and handles; rendering never waits for
library or network I/O. */
use crate::{
    model::{self, CATEGORY_PAGE_SIZE, Category, Choice, Page as View, Row, Viewport},
    musikcore::{Result, Runtime},
};
use ::musikcore::track_fields;
use eframe::egui;
use std::{
    cell::RefCell,
    collections::{BTreeMap, HashMap, HashSet},
    ops::Range,
    rc::{Rc, Weak},
    time::{Duration, Instant},
};

type Tracks = ::musikcore::TrackList;
type TrackPage = ::musikcore::TrackPage;
type Queue = ::musikcore::PlayQueue;
type Done<T> = Box<dyn FnOnce(::musikcore::Result<T>)>;

/* an owned query captures a category drag's intent even if browsing changes. */
#[derive(Clone)]
pub struct CategoryQuery {
    text: String,
    selections: Vec<(usize, i64)>,
    sort: ::musikcore::Sort,
    descending: bool,
    empty: bool,
}
#[derive(Clone)]
pub enum CategoryAction {
    Play,
    Append(i64),
    Queue(::musikcore::InsertPosition),
}
const CATEGORY_FIELDS: [::musikcore::TrackField<'static>; 3] =
    [track_fields::GENRE, track_fields::ARTIST, track_fields::ALBUM];

#[derive(Clone)]
enum Kind {
    Search(usize),
    Category(usize, usize),
    CategoryNames(usize, usize),
    RevealCategoryName(usize),
    RevealCategoryAnchor(usize, Choice),
    CategoryAction(CategoryAction, bool),
    QueuePlaylist,
    Playlists,
    Sources,
    Page(usize),
    Summary {
        revision: u64,
        offset: usize,
        seconds: f64,
        bytes: u64,
    },
    Write(String),
    CoverId(u64),
    Thumbnail(i64, u64),
}
enum Payload {
    Tracks(Tracks),
    Choices(::musikcore::CategoryPage),
    Playlists(Vec<::musikcore::Playlist>),
    Sources(Vec<::musikcore::LibrarySource>),
    Rows(TrackPage),
    Written,
    PlaylistSaved(::musikcore::Playlist),
    PlaylistDeleted(::musikcore::PlaylistId),
    CoverId(i64),
    Image(Vec<u8>),
}
struct Completion {
    source: u64,
    query: u64,
    ticket: u64,
    kind: Kind,
    result: Result<Payload>,
}
enum Event {
    Completion(Completion),
    Playback,
    Library,
    Remote(u64, u64, Option<String>),
    Queue,
    Playlist(::musikcore::PlaylistEvent, i64),
    Index(::musikcore::IndexerEvent),
}
type Inbox = Rc<RefCell<Vec<Event>>>;
/* preserve the view generation across asynchronous work so a cancelled or
superseded completion cannot update a different source or result window. */
struct Delivery {
    inbox: Inbox,
    source: u64,
    query: u64,
    ticket: u64,
    kind: Kind,
}
impl Delivery {
    fn finish(self, result: Result<Payload>) {
        self.inbox.borrow_mut().push(Event::Completion(Completion {
            source: self.source,
            query: self.query,
            ticket: self.ticket,
            kind: self.kind,
            result,
        }));
    }
}

pub struct Notice {
    pub text: String,
    pub error: bool,
    pub expires: Option<Instant>,
}

/* tracks pending work and rejects completions from replaced sources or queries. */
#[derive(Default)]
struct Requests {
    inbox: Inbox,
    source_revision: u64,
    generation: u64,
    ticket: u64,
    active: BTreeMap<u64, (::musikcore::Request, Kind)>,
    parts: BTreeMap<usize, Option<Vec<i64>>>,
    playlist_ticket: u64,
}

/* retains loaded track rows while missing metadata arrives asynchronously. */
#[derive(Default)]
struct TrackWindow {
    tracks: Option<Tracks>,
    summary: Option<(f64, u64)>,
    ids: Vec<i64>,
    rows: BTreeMap<usize, Row>,
    dirty_rows: HashSet<i64>,
    pending_pages: BTreeMap<usize, u64>,
    failed_pages: HashSet<usize>,
    viewport: Viewport,
}

/* keeps the playing track's cover and its pending cache reads together. */
#[derive(Default)]
pub struct Artwork {
    id: i64,
    revision: u64,
    track: (Option<String>, String, String),
    library: Option<::musikcore::Library>,
    pending: bool,
    pub texture: Option<egui::TextureHandle>,
    #[cfg(feature = "checks")]
    cached: bool,
    cache: crate::artwork::Cache,
    key: Option<String>,
}

/* holds the controls and lists shown for the selected library scope. */
#[derive(Default)]
pub struct Browsing {
    category_order: Vec<usize>,
    pub page: View,
    pub categories: [Category; 3],
    pub category_scroll: [Option<usize>; 3],
    pending_category_reveal: [Option<String>; 3],
    pub expanded: HashSet<i32>,
    pub nested_playlist: bool,
    /* rendering takes one cheap snapshot for the branches and combined list. */
    pub playlists: Rc<Vec<::musikcore::Playlist>>,
    pub sources: Vec<::musikcore::LibrarySource>,
    pub source: Option<::musikcore::SourceId>,
    pub sources_loading: bool,
    pub filter: String,
    pub order: ::musikcore::Sort,
    pub descending: bool,
    pub searching: bool,
    pub revision: u64,
    pub source_changed: bool,
}

impl Requests {
    fn next_ticket(&mut self) -> u64 {
        self.ticket += 1;
        self.ticket
    }
}

/* coordinates runtime services with browsing, request, row and artwork state.
callbacks run only during dispatch on the thread that created the library. */
pub struct Library {
    musikcore: Runtime,
    local: ::musikcore::Library,
    connections: connections::Connections,
    // The browser owns playback. Queue views observe that same session.
    playback: Weak<RefCell<::musikcore::Playback>>,
    events: ::musikcore::ContextEvents,
    indexer: ::musikcore::Indexer,
    saw_index_progress: bool,
    playback_key: Option<String>,
    queue_snapshot: Option<Queue>,
    pub notice: Option<Notice>,
    pub activity: crate::activity_log::ActivityLog,
    pub paths: Vec<String>,
    pub index_state: ::musikcore::IndexerState,
    pub index_updates: i32,
    index_dirty: bool,
    next_index_refresh: Instant,
    pub playing: Row,
    pub playback_state: ::musikcore::PlaybackState,
    requests: Requests,
    window: TrackWindow,
    pub artwork: Artwork,
    pub browse: Browsing,
}
impl Library {
    pub fn new(musikcore: Runtime, playback: &Rc<RefCell<::musikcore::Playback>>) -> Result<Self> {
        let local = musikcore.core().library().map_err(|e| e.to_string())?;
        let events = musikcore.core().events().map_err(|e| e.to_string())?;
        let indexer = musikcore.core().indexer().map_err(|e| e.to_string())?;
        musikcore.core().visualizers().set_spectrum_enabled(true).map_err(|e| e.to_string())?;
        let playback_state = playback.borrow().state().map_err(|e| e.to_string())?;
        let mut c = Self {
            musikcore,
            local,
            connections: Default::default(),
            playback: Rc::downgrade(playback),
            events,
            indexer,
            saw_index_progress: false,
            playback_key: None,
            queue_snapshot: None,
            notice: None,
            activity: Default::default(),
            paths: Vec::new(),
            index_state: ::musikcore::IndexerState::Idle,
            index_updates: 0,
            index_dirty: false,
            next_index_refresh: Instant::now(),
            playing: Row::default(),
            playback_state,
            requests: Requests::default(),
            window: TrackWindow::default(),
            artwork: Artwork::default(),
            browse: Browsing::default(),
        };
        #[cfg(unix)]
        if crate::daemon::enabled(c.core())? {
            c.set_daemon_mode(true)?;
        }
        c.refresh_index()?;
        c.update_player();
        c.refresh_lists()?;
        c.refresh()?;
        Ok(c)
    }
    pub fn report(&mut self, text: impl Into<String>, error: bool, timed: bool) {
        let text = text.into();
        if error {
            self.activity.append(&text);
        }
        self.notice = Some(Notice {
            text,
            error,
            expires: timed.then(|| Instant::now() + Duration::from_secs(4)),
        });
    }
    pub fn playback_action(&mut self, result: Result<()>) {
        if let Err(error) = result {
            self.activity.append(&error);
        }
    }
    pub fn action(&mut self, result: Result<()>) {
        if let Err(error) = result {
            self.report(error, true, false);
        }
    }
    pub(crate) fn library(&self) -> &::musikcore::Library {
        self.view(self.connections.bound)
    }
    pub fn core(&self) -> &::musikcore::Context {
        self.musikcore.core()
    }

    fn request<T: 'static>(
        &mut self,
        kind: Kind,
        submit: impl FnOnce(&Self, Done<T>) -> ::musikcore::Result<::musikcore::Request>,
        convert: impl FnOnce(T) -> Payload + 'static,
    ) -> Result<u64> {
        let ticket = self.requests.next_ticket();
        let completion = Delivery {
            inbox: self.requests.inbox.clone(),
            source: self.requests.source_revision,
            query: self.requests.generation,
            ticket,
            kind: kind.clone(),
        };
        let request = submit(
            self,
            Box::new(move |result| {
                completion.finish(result.map(convert).map_err(|error| error.to_string()));
            }),
        )
        .map_err(|error| error.to_string())?;
        self.requests.active.insert(ticket, (request, kind));
        Ok(ticket)
    }

    fn cancel_query(&mut self) {
        self.requests.generation += 1;
        let obsolete: Vec<_> = self
            .requests
            .active
            .iter()
            .filter(|(_, (_, kind))| {
                matches!(
                    kind,
                    Kind::Search(_)
                        | Kind::Category(..)
                        | Kind::CategoryNames(..)
                        | Kind::Page(_)
                        | Kind::Summary { .. }
                        | Kind::RevealCategoryName(_)
                        | Kind::RevealCategoryAnchor(..)
                )
            })
            .map(|(ticket, _)| *ticket)
            .collect();
        for ticket in obsolete {
            if let Some((id, kind)) = self.requests.active.remove(&ticket) {
                if let Kind::CategoryNames(field, _) = kind {
                    self.browse.categories[field].matching_keys = None;
                }
                let _ = id.cancel();
            }
        }
        self.requests.parts.clear();
        self.browse.category_scroll = [None; 3];
        self.browse.pending_category_reveal = Default::default();
        self.window.pending_pages.clear();
        self.window.failed_pages.clear();
    }
    #[cfg(feature = "checks")]
    pub fn artwork_check_state(&self) -> (i64, bool, bool) {
        (self.artwork.id, self.artwork.pending, self.artwork.cached)
    }
    #[cfg(feature = "checks")]
    pub fn requests_idle(&self) -> bool {
        self.requests.active.is_empty()
    }
    pub fn categories_loading(&self) -> bool {
        self.requests.active.values().any(|(_, kind)| matches!(kind, Kind::Category(..)))
    }
    pub fn totals(&self) -> Option<(f64, u64)> {
        self.window.summary.filter(|_| self.count() > 0)
    }
    pub fn count(&self) -> usize {
        self.window.ids.len()
    }
    pub fn ids(&self) -> &[i64] {
        &self.window.ids
    }
    fn local_key() -> String {
        format!("local:{}", std::env::var("XDG_CONFIG_HOME").unwrap_or_else(|_| "default".into()))
    }
    fn selected_key(&self) -> String {
        if let Some(id) = self.connections.bound {
            self.connections.sessions[&id].as_ref().ok().unwrap().key.clone()
        } else {
            Self::local_key()
        }
    }
    pub fn playing_in_view(&self) -> bool {
        self.has_active_track()
            && (self.browse.page == View::Queue
                || self.playback_key.as_ref().is_some_and(|key| *key == self.selected_key()))
    }
    pub fn has_active_track(&self) -> bool {
        (self.playing.id > 0 || !self.playing.title.is_empty() || !self.playing.artist.is_empty())
            && matches!(
                self.playback_state.transport_state,
                ::musikcore::PlaybackTransportState::Playing
                    | ::musikcore::PlaybackTransportState::Paused
                    | ::musikcore::PlaybackTransportState::Prepared
            )
    }
    pub fn current_queue_row(&self) -> Option<usize> {
        self.queue_snapshot.as_ref().and_then(Queue::current_row)
    }
    pub fn source_revision(&self) -> u64 {
        self.requests.source_revision
    }
    pub fn row(&self, index: usize) -> Option<&Row> {
        self.window.rows.get(&index)
    }
    pub fn failed(&self, index: usize) -> bool {
        self.window.failed_pages.contains(&(index / self.page_size() * self.page_size()))
    }
    fn page_size(&self) -> usize {
        if self.using_remote() {
            48
        } else {
            128
        }
    }
    pub fn viewport(&mut self, rows: Range<usize>, ui: &egui::Context) {
        self.update_viewport(rows, ui, false);
    }
    pub fn jump_viewport(&mut self, rows: Range<usize>, ui: &egui::Context) {
        self.update_viewport(rows, ui, true);
    }
    fn update_viewport(&mut self, rows: Range<usize>, ui: &egui::Context, jump: bool) {
        let now = Instant::now();
        self.window.viewport.update(rows.clone(), now);
        if rows.is_empty() {
            return;
        }
        let size = self.page_size();
        let start = rows.start / size;
        let end = (rows.end - 1) / size;
        /* seven pages bound metadata without throwing away overlap on resize. */
        let keep = start.saturating_sub(3) * size..(end + 4) * size;
        self.window.rows.retain(|row, _| keep.contains(row));
        if jump {
            let obsolete: Vec<_> = self
                .window
                .pending_pages
                .keys()
                .copied()
                .filter(|offset| !(start..=end).contains(&(offset / size)))
                .collect();
            for offset in obsolete {
                if let Some(ticket) = self.window.pending_pages.remove(&offset)
                    && let Some((request, _)) = self.requests.active.remove(&ticket)
                {
                    let _ = request.cancel();
                }
            }
        }
        let delay = self.window.viewport.remaining(self.using_remote() && !jump, now);
        if !delay.is_zero() {
            ui.request_repaint_after(delay);
            return;
        }
        for page in start..=end {
            if self.window.pending_pages.len() >= 2 {
                break;
            }
            let offset = page * size;
            let limit = size.min(self.count().saturating_sub(offset));
            if self.window.failed_pages.contains(&offset)
                || self.window.pending_pages.contains_key(&offset)
                || (offset..offset + limit).all(|row| {
                    self.window
                        .rows
                        .get(&row)
                        .is_some_and(|r| !self.window.dirty_rows.contains(&r.id))
                })
            {
                continue;
            }
            if let Err(error) = self.read_page(offset) {
                self.window.failed_pages.insert(offset);
                self.report(error, true, false);
            }
        }
    }
    fn read_page(&mut self, offset: usize) -> Result<()> {
        if self.window.tracks.is_none() {
            return Ok(());
        }
        let ticket = self.request(
            Kind::Page(offset),
            |c, done| {
                c.window.tracks.as_ref().expect("track selection").read(
                    c.core(),
                    ::musikcore::TrackRange {
                        offset,
                        limit: c.page_size(),
                        fields: &[
                            track_fields::TITLE,
                            track_fields::ARTIST,
                            track_fields::ALBUM,
                            track_fields::DURATION,
                            track_fields::SOURCE_ID,
                        ],
                    },
                    done,
                )
            },
            Payload::Rows,
        )?;
        self.window.pending_pages.insert(offset, ticket);
        Ok(())
    }

    pub fn refresh_index(&mut self) -> Result<()> {
        self.index_state = self.indexer.state().map_err(|e| e.to_string())?;
        self.paths = self.indexer.paths().map_err(|e| e.to_string())?;
        Ok(())
    }

    pub fn index_path(&mut self, path: &str, add: bool) -> Result<()> {
        if add {
            self.indexer.add_path(path)
        } else {
            self.indexer.remove_path(path)
        }
        .map_err(|e| e.to_string())?;
        self.refresh_index()?;
        self.scan()
    }

    pub fn cancel_scan(&mut self) -> Result<()> {
        self.indexer.cancel().map_err(|e| e.to_string())?;
        self.refresh_index()
    }

    pub fn scan(&mut self) -> Result<()> {
        self.indexer.schedule(::musikcore::Scan::Local).map_err(|e| e.to_string())?;
        self.refresh_index()
    }
}
impl Drop for Library {
    fn drop(&mut self) {
        let _ = self.core().visualizers().set_spectrum_enabled(false);
        self.connections.sessions.clear();
        /* shutdown settles callbacks while the presentation inbox is alive. */
        if let Err(error) = self.musikcore.close() {
            eprintln!("{error}");
        }
    }
}

#[cfg(feature = "checks")]
#[path = "../tests/integration/adapter.rs"]
pub(crate) mod adapter_checks;
