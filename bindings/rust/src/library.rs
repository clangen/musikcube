use crate::{
    Context, Error, ErrorKind, Request, Result, TrackField,
    context::Pending,
    error::{c_string, check, owned, string},
    ffi,
};
use std::{
    ffi::{CString, c_char, c_void},
    num::NonZeroI64,
    ptr,
    rc::Rc,
};

/* each native owner has one destructor. the marker keeps thread-affine
operations on the same thread even when no context is retained. */
macro_rules! handle {
    ($name:ident, $native:ident, $destroy:ident, $doc:literal $(, $scope:ident)?) => {
        #[doc = $doc]
        #[doc = "Move-only; not Clone, Copy, Send, or Sync. Drop releases the handle."]
        pub struct $name {
            pub(crate) raw: *mut ffi::$native,
            _thread: std::marker::PhantomData<std::rc::Rc<()>>,
            $( $scope: Option<Rc<LibraryHandle>>, )?
        }
        impl $name {
            pub(crate) unsafe fn adopt(raw: *mut ffi::$native) -> Result<Self> {
                if raw.is_null() {
                    return Err($crate::Error::binding(
                        $crate::ErrorKind::InvalidResponse,
                        "adopt handle",
                        "successful response had no handle",
                    ));
                }
                Ok(Self {
                    raw,
                    _thread: std::marker::PhantomData,
                    $( $scope: None, )?
                })
            }
            /// Access the native handle without transferring ownership.
            pub fn as_raw(&self) -> *mut ffi::$native {
                self.raw
            }
        }
        impl Drop for $name {
            fn drop(&mut self) {
                unsafe {
                    ffi::$destroy(&mut self.raw);
                }
            }
        }
    };
}
pub(crate) use handle;
/// Choose whether a local library may create or modify its database.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum LibraryAccess {
    /// Open on first read, without creating or migrating the database.
    ReadOnly,
    /// Open or create a writable library and migrate older databases.
    ReadWrite,
}

handle!(LibraryHandle, mc_library, mc_library_destroy, "Shared origin for library-scoped IDs.");

impl std::fmt::Debug for LibraryHandle {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str("Library")
    }
}

impl PartialEq for LibraryHandle {
    fn eq(&self, other: &Self) -> bool {
        unsafe { ffi::mc_library_is_same(self.raw, other.raw) }
    }
}
impl Eq for LibraryHandle {}

/// An owned library view. Tracks, scoped IDs and pending requests can retain
/// its library after this handle is dropped. Not Clone, Copy, Send or Sync.
pub struct Library {
    scope: Rc<LibraryHandle>,
}

impl Library {
    pub(crate) unsafe fn adopt(raw: *mut ffi::mc_library) -> Result<Self> {
        Ok(Self {
            scope: Rc::new(unsafe { LibraryHandle::adopt(raw)? }),
        })
    }

    /// Borrow the native handle without transferring ownership.
    pub fn as_raw(&self) -> *mut ffi::mc_library {
        self.scope.as_raw()
    }

    pub(crate) fn retain(&self) -> Self {
        Self {
            scope: self.scope.clone(),
        }
    }

    /// Whether both views accept the same IDs, independently of their filters.
    pub fn same_library(&self, other: &Self) -> bool {
        self.scope == other.scope
    }
}
handle!(
    TrackList,
    mc_track_list,
    mc_track_list_destroy,
    "An ordered track selection. Membership and order stay fixed while metadata can change.",
    scope
);
handle!(
    TrackRef,
    mc_track_ref,
    mc_track_ref_destroy,
    "One track in its originating library. Use this to keep track IDs with their library."
);
handle!(
    TrackPage,
    mc_track_page,
    mc_track_page_destroy,
    "Owned metadata. Its strings can be read without copying until this page is dropped."
);

/// How search text matches metadata.
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub enum SearchMode {
    #[default]
    /// Match a literal substring.
    Substring,
    /// Match a regular expression.
    Regex,
}

impl SearchMode {
    pub(crate) fn raw(self) -> u32 {
        match self {
            Self::Substring => ffi::MC_TRACK_SEARCH_SUBSTRING,
            Self::Regex => ffi::MC_TRACK_SEARCH_REGEX,
        }
    }
}

/// The order of tracks in a search result.
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub enum Sort {
    #[default]
    /// Sort by album, preserving grouped album boundaries.
    Album,
    /// Track title order.
    Title,
    /// Sort by artist.
    Artist,
    /// Sort by added, lowest or earliest first.
    DateAddedAscending,
    /// Sort by added, highest or latest first.
    DateAddedDescending,
    /// Sort by updated, lowest or earliest first.
    DateUpdatedAscending,
    /// Sort by updated, highest or latest first.
    DateUpdatedDescending,
    /// Sort by last played, lowest or earliest first.
    LastPlayedAscending,
    /// Sort by last played, highest or latest first.
    LastPlayedDescending,
    /// Sort by rating, lowest or earliest first.
    RatingAscending,
    /// Sort by rating, highest or latest first.
    RatingDescending,
    /// Sort by play count, lowest or earliest first.
    PlayCountAscending,
    /// Sort by play count, highest or latest first.
    PlayCountDescending,
    /// Sort by genre.
    Genre,
    /// Sort by track duration.
    Duration,
}

impl Sort {
    pub(crate) fn raw(self) -> u32 {
        match self {
            Self::Album => ffi::MC_TRACK_SEARCH_ALBUM,
            Self::Title => ffi::MC_TRACK_SEARCH_TITLE,
            Self::Artist => ffi::MC_TRACK_SEARCH_ARTIST,
            Self::DateAddedAscending => ffi::MC_TRACK_SEARCH_DATE_ADDED_ASC,
            Self::DateAddedDescending => ffi::MC_TRACK_SEARCH_DATE_ADDED_DESC,
            Self::DateUpdatedAscending => ffi::MC_TRACK_SEARCH_DATE_UPDATED_ASC,
            Self::DateUpdatedDescending => ffi::MC_TRACK_SEARCH_DATE_UPDATED_DESC,
            Self::LastPlayedAscending => ffi::MC_TRACK_SEARCH_LAST_PLAYED_ASC,
            Self::LastPlayedDescending => ffi::MC_TRACK_SEARCH_LAST_PLAYED_DESC,
            Self::RatingAscending => ffi::MC_TRACK_SEARCH_RATING_ASC,
            Self::RatingDescending => ffi::MC_TRACK_SEARCH_RATING_DESC,
            Self::PlayCountAscending => ffi::MC_TRACK_SEARCH_PLAY_COUNT_ASC,
            Self::PlayCountDescending => ffi::MC_TRACK_SEARCH_PLAY_COUNT_DESC,
            Self::Genre => ffi::MC_TRACK_SEARCH_GENRE,
            Self::Duration => ffi::MC_TRACK_SEARCH_DURATION,
        }
    }
}

/// Maximum category selections across all fields in a library filter.
pub const MAX_FILTER_SELECTIONS: usize = ffi::MC_LIBRARY_FILTER_MAX_SELECTIONS as usize;

/// A shared set of constraints for category and track queries.
#[derive(Clone, Copy, Debug, Default)]
pub struct LibraryFilter<'a> {
    /// Search visible tracks by title, artist, album or genre.
    pub track_filter: &'a str,
    /// How track text is matched.
    pub track_match_mode: SearchMode,
    /// Category values that matching tracks must belong to.
    pub selections: &'a [CategorySelection<'a>],
}

/// Stable track search with shared browse constraints and ordering.
#[derive(Clone, Copy, Debug, Default)]
pub struct Search<'a> {
    /// Constraints shared with category and paged track queries.
    pub filter: LibraryFilter<'a>,
    /// Track ordering; album order by default.
    pub sort: Sort,
}

/// Which rows and metadata keys to read. Zero limit uses the context default;
/// an empty field list requests the title. Inputs are copied before returning.
#[derive(Clone, Copy, Debug, Default)]
pub struct TrackRange<'a> {
    /// Number of rows to skip, starting at zero.
    pub offset: usize,
    /// Maximum rows to read. Zero uses the context default.
    pub limit: usize,
    /// Metadata keys in the desired output order. Empty requests title.
    pub fields: &'a [TrackField<'a>],
}

/// A host-configured library to select.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum LibraryKind {
    /// The host's local library or local scan paths.
    Local,
    /// A remote server library.
    Remote,
}

impl LibraryKind {
    pub(crate) fn raw(self) -> u32 {
        match self {
            Self::Local => ffi::MC_LIBRARY_LOCAL,
            Self::Remote => ffi::MC_LIBRARY_REMOTE,
        }
    }
}

/// A category constraint. Keys are opaque and scoped to their library and field.
#[derive(Clone, Copy, Debug)]
pub struct CategorySelection<'a> {
    /// Metadata field owning the category key.
    pub field: TrackField<'a>,
    /// Opaque key returned by a category query; zero is valid.
    pub key: i64,
}
impl<'a> CategorySelection<'a> {
    /// Select a previously returned category key.
    pub fn new(field: TrackField<'a>, key: i64) -> Self {
        Self {
            field,
            key,
        }
    }
}
/* CString owns a separate buffer, so growing the vector keeps every pointer
valid until the native submission has copied the query. */
fn store_text(strings: &mut Vec<CString>, value: &str) -> Result<*const c_char> {
    let text = c_string(value)?;
    let pointer = text.as_ptr();
    strings.push(text);
    Ok(pointer)
}

fn native_selections(
    strings: &mut Vec<CString>,
    selections: &[CategorySelection<'_>],
) -> Result<Vec<ffi::mc_category_selection>> {
    selections
        .iter()
        .map(|selection| {
            Ok(ffi::mc_category_selection {
                field: store_text(strings, selection.field.as_str())?,
                key: selection.key,
            })
        })
        .collect()
}

fn native_filter(
    strings: &mut Vec<CString>,
    filter: LibraryFilter<'_>,
    selections: &[ffi::mc_category_selection],
) -> Result<ffi::mc_library_filter> {
    Ok(ffi::mc_library_filter {
        track_filter: store_text(strings, filter.track_filter)?,
        track_match_mode: filter.track_match_mode.raw(),
        selections: selections.as_ptr(),
        selection_count: selections.len(),
    })
}

/// Browse category values present on tracks matching shared constraints.
#[derive(Clone, Debug)]
pub struct RelatedCategoriesQuery<'a> {
    /// Optional substring to match names within this category pane.
    pub name_filter: &'a str,
    /// Built-in category field to browse.
    pub field: TrackField<'a>,
    /// Shared track membership constraints.
    pub filter: LibraryFilter<'a>,
    /// Optional category key whose index is returned.
    pub anchor_key: Option<i64>,
    /// Zero-based page offset.
    pub offset: usize,
    /// Maximum entries; zero uses the native default.
    pub limit: usize,
}
impl<'a> RelatedCategoriesQuery<'a> {
    /// Request the first page of a built-in category field.
    pub fn new(field: TrackField<'a>) -> Self {
        Self {
            field,
            name_filter: "",
            filter: LibraryFilter::default(),
            anchor_key: None,
            offset: 0,
            limit: ffi::MC_CATEGORY_QUERY_DEFAULT_LIMIT as usize,
        }
    }
}
/// Look up category names for any supported metadata field.
#[derive(Clone, Debug)]
pub struct CategoryNameQuery<'a> {
    /// Metadata field whose names are listed.
    pub field: TrackField<'a>,
    /// Name text; empty matches all values.
    pub name_filter: &'a str,
    /// How the name filter is matched.
    pub name_match_mode: SearchMode,
    /// Optional category key whose index is returned.
    pub anchor_key: Option<i64>,
    /// Zero-based page offset.
    pub offset: usize,
    /// Maximum entries; zero uses the native default.
    pub limit: usize,
}
impl<'a> CategoryNameQuery<'a> {
    /// Request the first page of names for a metadata field.
    pub fn new(field: TrackField<'a>) -> Self {
        Self {
            field,
            name_filter: "",
            name_match_mode: SearchMode::Substring,
            anchor_key: None,
            offset: 0,
            limit: ffi::MC_CATEGORY_QUERY_DEFAULT_LIMIT as usize,
        }
    }
}

/// Owned category values, their total count and an optional anchor position.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct CategoryPage {
    /// Values in the requested page.
    pub entries: Vec<Category>,
    /// Number of values matching the query, even if the page is empty.
    pub total: usize,
    /// Zero-based position of the requested anchor, when found.
    pub anchor_index: Option<usize>,
}

/// One category value; its ID belongs to the queried library and field.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Category {
    /// Opaque key scoped to the originating library and field. Zero is valid.
    pub key: i64,
    /// Current value, using the declared type.
    pub value: String,
}

macro_rules! library_id {
    ($name:ident, $doc:literal) => {
        #[doc = $doc]
        #[derive(Clone, Debug)]
        pub struct $name {
            value: NonZeroI64,
            scope: Rc<LibraryHandle>,
        }

        impl $name {
            fn new(value: i64, scope: &Rc<LibraryHandle>) -> Result<Self> {
                let value =
                    NonZeroI64::new(value).filter(|value| value.get() > 0).ok_or_else(|| {
                        Error::binding(
                            ErrorKind::InvalidArgument,
                            "library ID",
                            "a library ID must be positive",
                        )
                    })?;
                Ok(Self {
                    value,
                    scope: Rc::clone(scope),
                })
            }

            /// The numeric value, scoped to the original library.
            pub fn as_raw(&self) -> i64 {
                self.value.get()
            }

            fn in_scope(&self, scope: &Rc<LibraryHandle>) -> Result<i64> {
                if &self.scope == scope {
                    Ok(self.as_raw())
                } else {
                    Err(Error::binding(
                        ErrorKind::InvalidArgument,
                        "library ID",
                        "ID belongs to another library or connection",
                    ))
                }
            }
        }

        impl PartialEq for $name {
            fn eq(&self, other: &Self) -> bool {
                self.value == other.value && self.scope == other.scope
            }
        }
        impl Eq for $name {}
    };
}

library_id!(PlaylistId, "A saved playlist ID scoped to its originating library.");
library_id!(TrackId, "A track ID scoped to its originating library.");

/// A source ID scoped to its originating library. Zero represents files.
#[derive(Clone, Debug)]
pub struct SourceId {
    value: i32,
    library: Rc<LibraryHandle>,
}
impl SourceId {
    fn new(value: i32, library: &Rc<LibraryHandle>) -> Result<Self> {
        if value < 0 {
            return Err(Error::binding(
                ErrorKind::InvalidArgument,
                "source ID",
                "source ID must be nonnegative",
            ));
        }
        Ok(Self {
            value,
            library: Rc::clone(library),
        })
    }

    fn in_scope(&self, library: &Rc<LibraryHandle>) -> Result<i32> {
        if &self.library != library {
            return Err(Error::binding(
                ErrorKind::InvalidArgument,
                "source ID",
                "source ID belongs to another library or connection",
            ));
        }
        Ok(self.value)
    }

    /// Numeric ID for diagnostics or explicitly scoped native calls.
    pub fn as_raw(&self) -> i32 {
        self.value
    }
}
impl PartialEq for SourceId {
    fn eq(&self, other: &Self) -> bool {
        self.value == other.value && self.library == other.library
    }
}
impl Eq for SourceId {}

/// An available library source, including sources that contain no tracks.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct LibrarySource {
    /// Identifier belonging to the queried library handle.
    pub id: SourceId,
    /// Owned display label supplied by the library.
    pub label: String,
}

/// Browsing filters copied by `Library::set_scope()`. Playback queues and
/// already delivered track results keep their original membership.
#[derive(Clone, Debug, Default, Eq, PartialEq)]
pub struct LibraryScope {
    /// None includes all sources, including newly added ones. Some(empty)
    /// matches no sources. IDs must come from this library's source list.
    pub sources: Option<Vec<SourceId>>,
}

/// How a playlist determines its contents.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PlaylistKind {
    /// Explicit, ordered track occurrences.
    Manual,
    /// A query evaluated on each open.
    Smart,
}

/// A saved playlist in the queried library.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Playlist {
    /// Only manual playlists support membership edits.
    pub kind: PlaylistKind,
    /// Identifier scoped to the originating library.
    pub id: PlaylistId,
    /// Human-readable display name.
    pub name: String,
    /// Owning source, or None for a global playlist that accepts every source.
    /// Source zero represents music files and remains distinct from global.
    pub source: Option<SourceId>,
}

/// An album and its library-scoped cover ID. Zero means no cover.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Album {
    /// Identifier scoped to the originating library, driver, or plugin.
    pub id: i64,
    /// Display title.
    pub title: String,
    /// Display name of the album artist.
    pub artist: String,
    /// Library-scoped cover ID. Zero means no artwork.
    pub thumbnail_id: i64,
}

pub(crate) unsafe fn status<T>(
    code: i32,
    error: *const ffi::mc_error,
    operation: &'static str,
    value: impl FnOnce() -> Result<T>,
) -> Result<T> {
    if code == 0 {
        value()
    } else {
        Err(unsafe { Error::native(operation, code, error) })
    }
}
pub(crate) unsafe fn slice<'a, T>(data: *const T, count: usize) -> Result<&'a [T]> {
    if count == 0 {
        return Ok(&[]);
    }
    if data.is_null() || count > isize::MAX as usize / size_of::<T>().max(1) {
        return Err(Error::binding(
            ErrorKind::InvalidResponse,
            "read response",
            "invalid native array",
        ));
    }
    Ok(unsafe { std::slice::from_raw_parts(data, count) })
}

fn fields(strings: &mut Vec<CString>, values: &[TrackField<'_>]) -> Result<Vec<*const c_char>> {
    values.iter().map(|field| store_text(strings, field.as_str())).collect()
}

/* C transfers handle payloads but only lends diagnostics and list storage.
adopt handles before inspecting status so either branch releases them; copy
callback-scoped values before invoking the Rust closure through Pending. */
unsafe extern "C" fn result_done(
    code: i32,
    raw: *mut ffi::mc_track_list,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    let handle = if raw.is_null() {
        None
    } else {
        Some(unsafe { TrackList::adopt(raw) })
    };
    unsafe {
        Pending::finish(data, || {
            status(code, error, "open tracks", || {
                handle.unwrap_or_else(|| TrackList::adopt(ptr::null_mut()))
            })
        });
    }
}

unsafe extern "C" fn page_done(
    code: i32,
    raw: *mut ffi::mc_track_page,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    let handle = if raw.is_null() {
        None
    } else {
        Some(unsafe { TrackPage::adopt(raw) })
    };
    unsafe {
        Pending::finish(data, || {
            status(code, error, "read metadata", || {
                handle.unwrap_or_else(|| TrackPage::adopt(ptr::null_mut()))
            })
        });
    }
}

unsafe extern "C" fn categories_done(
    code: i32,
    page: *const ffi::mc_category_page,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::<CategoryPage>::finish(data, || {
            status(code, error, "query categories", || {
                let page = page.as_ref().ok_or_else(|| {
                    Error::binding(
                        ErrorKind::InvalidResponse,
                        "query categories",
                        "missing category page",
                    )
                })?;
                let (entries, count, total, anchor_index) =
                    (page.entries, page.count, page.total, page.anchor_index);
                if count > total || (anchor_index != usize::MAX && anchor_index >= total) {
                    return Err(Error::binding(
                        ErrorKind::InvalidResponse,
                        "query categories",
                        "category page has an invalid total or anchor index",
                    ));
                }
                let entries = slice(entries, count)?
                    .iter()
                    .map(|entry| {
                        Ok(Category {
                            key: entry.key,
                            value: owned(entry.value)?,
                        })
                    })
                    .collect::<Result<Vec<_>>>()?;
                Ok(CategoryPage {
                    entries,
                    total,
                    anchor_index: (anchor_index != usize::MAX).then_some(anchor_index),
                })
            })
        });
    }
}

type SourceEntries = Vec<(i32, String)>;

unsafe extern "C" fn sources_done(
    code: i32,
    entries: *const ffi::mc_library_source,
    count: usize,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::<SourceEntries>::finish(data, || {
            status(code, error, "list sources", || {
                slice(entries, count)?
                    .iter()
                    .map(|entry| Ok((entry.id, owned(entry.label)?)))
                    .collect()
            })
        });
    }
}

unsafe extern "C" fn fields_done(
    code: i32,
    entries: *const *const std::ffi::c_char,
    count: usize,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::<Vec<String>>::finish(data, || {
            status(code, error, "list fields", || {
                slice(entries, count)?.iter().map(|e| crate::error::copy_c_string(*e)).collect()
            })
        });
    }
}

/// Schema, query tree and saved smart playlist operations.
pub mod predicates;

struct PlaylistRow {
    id: i64,
    name: String,
    source: Option<i32>,
    kind: PlaylistKind,
}

impl PlaylistRow {
    // Copy all borrowed data before dispatch returns to the SDK.
    unsafe fn read(entry: &ffi::mc_playlist_entry) -> Result<Self> {
        let invalid =
            |message| Error::binding(ErrorKind::InvalidResponse, "read playlist", message);
        Ok(Self {
            id: entry.id,
            name: unsafe { owned(entry.name)? },
            source: match entry.ownership {
                ffi::MC_PLAYLIST_GLOBAL => None,
                ffi::MC_PLAYLIST_SOURCE => Some(entry.source_id),
                _ => return Err(invalid("invalid playlist ownership")),
            },
            kind: match entry.kind {
                ffi::MC_PLAYLIST_MANUAL => PlaylistKind::Manual,
                ffi::MC_PLAYLIST_SMART => PlaylistKind::Smart,
                _ => return Err(invalid("unknown playlist kind")),
            },
        })
    }

    fn bind(self, scope: &Rc<LibraryHandle>) -> Result<Playlist> {
        Ok(Playlist {
            id: PlaylistId::new(self.id, scope)?,
            name: self.name,
            source: self.source.map(|id| SourceId::new(id, scope)).transpose()?,
            kind: self.kind,
        })
    }
}

type PlaylistEntries = Vec<PlaylistRow>;

unsafe extern "C" fn playlists_done(
    code: i32,
    entries: *const ffi::mc_playlist_entry,
    count: usize,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::<PlaylistEntries>::finish(data, || {
            status(code, error, "list playlists", || {
                slice(entries, count)?.iter().map(|entry| PlaylistRow::read(entry)).collect()
            })
        });
    }
}

unsafe extern "C" fn albums_done(
    code: i32,
    entries: *const ffi::mc_album_entry,
    count: usize,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::<Vec<Album>>::finish(data, || {
            status(code, error, "list albums", || {
                slice(entries, count)?
                    .iter()
                    .map(|e| {
                        Ok(Album {
                            id: e.id,
                            title: owned(e.title)?,
                            artist: owned(e.artist)?,
                            thumbnail_id: e.thumbnail_id,
                        })
                    })
                    .collect()
            })
        });
    }
}

unsafe extern "C" fn thumbnail_done(
    code: i32,
    image: ffi::mc_byte_view,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::finish(data, || {
            status(code, error, "read thumbnail", || Ok(slice(image.data, image.length)?.to_vec()))
        });
    }
}

unsafe extern "C" fn write_done(
    code: i32,
    id: i64,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::finish(data, || status(code, error, "write playlist", || Ok(id)));
    }
}

unsafe extern "C" fn rating_done(code: i32, error: *const ffi::mc_error, data: *mut c_void) {
    unsafe {
        Pending::finish(data, || status(code, error, "set rating", || Ok(())));
    }
}

impl Context {
    /// Retain the currently selected library. No selection returns NotFound.
    pub fn library(&self) -> Result<Library> {
        self.ensure_running()?;

        let mut raw = ptr::null_mut();
        check("get library", unsafe { ffi::mc_context_get_library(self.as_raw(), &mut raw) })?;
        unsafe { Library::adopt(raw) }
    }
    /// Select a library. Clearing is supported only without managed libraries.
    pub fn set_library(&self, library: Option<&Library>) -> Result<()> {
        self.ensure_running()?;

        check("set library", unsafe {
            ffi::mc_context_set_library(self.as_raw(), library.map_or(ptr::null(), |l| l.as_raw()))
        })
    }
    /// Select a host-configured library, including its playback connection.
    pub fn select_library(&self, kind: LibraryKind) -> Result<()> {
        self.ensure_running()?;

        check("select library", unsafe {
            ffi::mc_context_select_library(self.as_raw(), kind.raw())
        })
    }
    /// Retry the host-configured remote library using its saved settings.
    pub fn reconnect_remote(&self) -> Result<()> {
        self.ensure_running()?;

        check("reconnect remote", unsafe {
            ffi::mc_context_reconnect_remote_library(self.as_raw())
        })
    }
}

impl Library {
    /// Enumerate all available sources independently of the active browsing scope.
    /// Requires a managed library; standalone read-only libraries return Unsupported.
    /// Labels are copied before native callback storage expires. Delivery runs
    /// once during context dispatch or shutdown, including on cancellation.
    pub fn sources(
        &self,
        context: &Context,
        done: impl FnOnce(Result<Vec<LibrarySource>>) + 'static,
    ) -> Result<Request> {
        let library = Rc::clone(&self.scope);
        context.submit(
            "list sources",
            move |result: Result<SourceEntries>| {
                done(result.and_then(|entries| {
                    entries
                        .into_iter()
                        .map(|(id, label)| {
                            Ok(LibrarySource {
                                id: SourceId::new(id, &library)?,
                                label,
                            })
                        })
                        .collect()
                }));
            },
            |data, request| unsafe {
                ffi::mc_library_list_sources_async(
                    context.as_raw(),
                    self.as_raw(),
                    Some(sources_done),
                    data,
                    request,
                )
            },
        )
    }

    /// Copy the current browsing selection. The returned value owns its IDs
    /// and stays readable after another scope update or library destruction.
    pub fn scope(&self) -> Result<LibraryScope> {
        let mut snapshot = ptr::null_mut();
        check("get library scope", unsafe {
            ffi::mc_library_get_scope(self.as_raw(), &mut snapshot)
        })?;
        let result = (|| unsafe {
            let scope = ffi::mc_library_scope_read(snapshot).as_ref().ok_or_else(|| {
                Error::binding(
                    ErrorKind::InvalidResponse,
                    "get library scope",
                    "missing scope snapshot",
                )
            })?;
            let sources = if let Some(filter) = scope.sources.as_ref() {
                Some(
                    slice(filter.ids, filter.count)?
                        .iter()
                        .map(|id| SourceId::new(*id, &self.scope))
                        .collect::<Result<_>>()?,
                )
            } else {
                None
            };
            Ok(LibraryScope {
                sources,
            })
        })();
        unsafe {
            ffi::mc_library_scope_destroy(&mut snapshot);
        }
        result
    }

    /// Replace browsing filters, cancelling pending scoped queries. Native code
    /// copies all inputs before returning. Foreign-library IDs are rejected
    /// before calling the C API. Default restores all sources.
    pub fn set_scope(&self, scope: &LibraryScope) -> Result<()> {
        let ids = scope
            .sources
            .as_ref()
            .map(|sources| {
                sources
                    .iter()
                    .map(|source| source.in_scope(&self.scope))
                    .collect::<Result<Vec<_>>>()
            })
            .transpose()?;
        let filter = ffi::mc_library_source_filter {
            ids: ids.as_ref().map_or(ptr::null(), |ids| ids.as_ptr()),
            count: ids.as_ref().map_or(0, Vec::len),
        };
        let native = ffi::mc_library_scope {
            struct_size: size_of::<ffi::mc_library_scope>() as u32,
            sources: if ids.is_some() {
                &filter
            } else {
                ptr::null()
            },
        };
        check("set library scope", unsafe { ffi::mc_library_set_scope(self.as_raw(), &native) })
    }

    /// Bind a numeric track ID known to belong to this library.
    /// Prefer `TrackList::track_id` or `TrackRef::track_id` for IDs obtained from a result.
    pub fn track_id_from_raw(&self, id: i64) -> Result<TrackId> {
        TrackId::new(id, &self.scope)
    }

    /// Bind a numeric playlist ID known to belong to this library.
    /// Prefer the scoped ID returned by `playlists` or `create_playlist`.
    pub fn playlist_id_from_raw(&self, id: i64) -> Result<PlaylistId> {
        PlaylistId::new(id, &self.scope)
    }

    fn submit_tracks(
        &self,
        context: &Context,
        operation: &'static str,
        done: impl FnOnce(Result<TrackList>) + 'static,
        call: impl FnOnce(*mut c_void, *mut ffi::mc_request_id) -> i32,
    ) -> Result<Request> {
        let scope = Rc::clone(&self.scope);
        context.submit(
            operation,
            move |result: Result<TrackList>| {
                done(result.map(|mut tracks| {
                    tracks.scope = Some(scope);
                    tracks
                }));
            },
            call,
        )
    }

    /// Open an independent view for use with any context. Read-write opens
    /// run synchronously and share a writer when the database is already open.
    /// Each view has its own source filters. Use Context::set_library to select it.
    pub fn open_local(directory: &std::path::Path, access: LibraryAccess) -> Result<Self> {
        let path = directory.to_str().ok_or_else(|| {
            Error::binding(ErrorKind::InvalidUtf8, "open library", "path must be UTF-8")
        })?;

        let path = crate::error::c_string(path)?;
        let mut raw = ptr::null_mut();
        let mode = match access {
            LibraryAccess::ReadOnly => ffi::MC_LIBRARY_READ_ONLY,
            LibraryAccess::ReadWrite => ffi::MC_LIBRARY_READ_WRITE,
        };
        let status = unsafe { ffi::mc_library_open_local(path.as_ptr(), mode, &mut raw) };
        check("open library", status)?;
        unsafe { Self::adopt(raw) }
    }
    /// Build a selection without a query. Order and duplicate IDs are preserved.
    pub fn make_tracks(&self, ids: &[i64]) -> Result<TrackList> {
        let mut raw = ptr::null_mut();
        check("make tracks", unsafe {
            ffi::mc_library_make_track_list(self.as_raw(), ids.as_ptr(), ids.len(), &mut raw)
        })?;
        let mut tracks = unsafe { TrackList::adopt(raw)? };
        tracks.scope = Some(Rc::clone(&self.scope));
        Ok(tracks)
    }
    /// Search asynchronously. `done` runs once during context dispatch or shutdown,
    /// never before this method returns. Dropping Request does not cancel it.
    pub fn search(
        &self,
        context: &Context,
        search: Search<'_>,
        done: impl FnOnce(Result<TrackList>) + 'static,
    ) -> Result<Request> {
        let mut strings = Vec::new();
        let selections = native_selections(&mut strings, search.filter.selections)?;
        let filter = native_filter(&mut strings, search.filter, &selections)?;
        let options = ffi::mc_track_search {
            struct_size: size_of::<ffi::mc_track_search>() as u32,
            filter,
            order: search.sort.raw(),
        };
        self.submit_tracks(context, "search tracks", done, |data, id| unsafe {
            ffi::mc_library_open_track_search_async(
                context.as_raw(),
                self.as_raw(),
                &options,
                Some(result_done),
                data,
                id,
            )
        })
    }
    /// Read a metadata page matching a title substring. `done` runs on dispatch;
    /// the page owns its text after the callback returns.
    pub fn query(
        &self,
        context: &Context,
        filter: LibraryFilter<'_>,
        range: TrackRange<'_>,
        done: impl FnOnce(Result<TrackPage>) + 'static,
    ) -> Result<Request> {
        let mut strings = Vec::new();
        let keys = fields(&mut strings, range.fields)?;
        let selections = native_selections(&mut strings, filter.selections)?;
        let filter = native_filter(&mut strings, filter, &selections)?;

        let query = ffi::mc_track_query {
            struct_size: size_of::<ffi::mc_track_query>() as u32,
            filter,
            fields: keys.as_ptr(),
            field_count: keys.len(),
            offset: range.offset,
            limit: range.limit,
            flags: 0,
        };
        context.submit("query tracks", done, |data, id| unsafe {
            ffi::mc_library_query_tracks_async(
                context.as_raw(),
                self.as_raw(),
                &query,
                Some(page_done),
                data,
                id,
            )
        })
    }
    /// Evaluate a smart playlist or open a manual playlist preserving duplicate occurrences.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn playlist(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        done: impl FnOnce(Result<TrackList>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        self.submit_tracks(context, "playlist", done, |data, id| unsafe {
            ffi::mc_library_open_playlist_async(
                context.as_raw(),
                self.as_raw(),
                playlist,
                Some(result_done),
                data,
                id,
            )
        })
    }
    /// Open tracks belonging to a category in this library.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn category(
        &self,
        context: &Context,
        field: TrackField<'_>,
        category: i64,
        sort: Sort,
        done: impl FnOnce(Result<TrackList>) + 'static,
    ) -> Result<Request> {
        let field = crate::error::c_string(field.as_str())?;
        self.submit_tracks(context, "category", done, |data, id| unsafe {
            ffi::mc_library_open_category_async(
                context.as_raw(),
                self.as_raw(),
                field.as_ptr(),
                category,
                sort.raw(),
                Some(result_done),
                data,
                id,
            )
        })
    }
    /// Open the ordered tracks below a directory.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn directory(
        &self,
        context: &Context,
        directory: &str,
        done: impl FnOnce(Result<TrackList>) + 'static,
    ) -> Result<Request> {
        let directory = crate::error::c_string(directory)?;
        self.submit_tracks(context, "directory", done, |data, id| unsafe {
            ffi::mc_library_open_directory_async(
                context.as_raw(),
                self.as_raw(),
                directory.as_ptr(),
                Some(result_done),
                data,
                id,
            )
        })
    }
    /// List metadata keys available for browsing.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn category_fields(
        &self,
        context: &Context,
        done: impl FnOnce(Result<Vec<String>>) + 'static,
    ) -> Result<Request> {
        context.submit("category fields", done, |data, id| unsafe {
            ffi::mc_library_list_category_fields_async(
                context.as_raw(),
                self.as_raw(),
                Some(fields_done),
                data,
                id,
            )
        })
    }
    /// Browse a page of category values present on matching tracks.
    pub fn get_related_categories(
        &self,
        context: &Context,
        query: &RelatedCategoriesQuery<'_>,
        done: impl FnOnce(Result<CategoryPage>) + 'static,
    ) -> Result<Request> {
        let mut strings = Vec::new();
        let selections = native_selections(&mut strings, query.filter.selections)?;
        let filter = native_filter(&mut strings, query.filter, &selections)?;
        let raw = ffi::mc_related_categories_query {
            struct_size: size_of::<ffi::mc_related_categories_query>() as u32,
            field: store_text(&mut strings, query.field.as_str())?,
            filter,
            anchor_key: query.anchor_key.as_ref().map_or(ptr::null(), |key| key as *const i64),
            offset: query.offset,
            limit: query.limit,
            name_filter: store_text(&mut strings, query.name_filter)?,
        };
        context.submit("browse categories", done, |data, id| unsafe {
            ffi::mc_library_get_related_categories_async(
                context.as_raw(),
                self.as_raw(),
                &raw,
                Some(categories_done),
                data,
                id,
            )
        })
    }
    /// Look up category names independently of track constraints.
    pub fn filter_categories_by_name(
        &self,
        context: &Context,
        query: &CategoryNameQuery<'_>,
        done: impl FnOnce(Result<CategoryPage>) + 'static,
    ) -> Result<Request> {
        let mut strings = Vec::new();
        let raw = ffi::mc_category_name_query {
            struct_size: size_of::<ffi::mc_category_name_query>() as u32,
            field: store_text(&mut strings, query.field.as_str())?,
            name_filter: store_text(&mut strings, query.name_filter)?,
            name_match_mode: query.name_match_mode.raw(),
            anchor_key: query.anchor_key.as_ref().map_or(ptr::null(), |key| key as *const i64),
            offset: query.offset,
            limit: query.limit,
        };
        context.submit("lookup categories", done, |data, id| unsafe {
            ffi::mc_library_filter_categories_by_name_async(
                context.as_raw(),
                self.as_raw(),
                &raw,
                Some(categories_done),
                data,
                id,
            )
        })
    }

    /// List albums matching a substring, including their cover IDs.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn albums(
        &self,
        context: &Context,
        filter: &str,
        done: impl FnOnce(Result<Vec<Album>>) + 'static,
    ) -> Result<Request> {
        let filter = crate::error::c_string(filter)?;
        context.submit("albums", done, |data, id| unsafe {
            ffi::mc_library_list_albums_async(
                context.as_raw(),
                self.as_raw(),
                filter.as_ptr(),
                Some(albums_done),
                data,
                id,
            )
        })
    }
    /// Read encoded artwork. Missing covers return NotFound.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn thumbnail(
        &self,
        context: &Context,
        thumbnail: i64,
        done: impl FnOnce(Result<Vec<u8>>) + 'static,
    ) -> Result<Request> {
        context.submit("thumbnail", done, |data, id| unsafe {
            ffi::mc_library_read_thumbnail_async(
                context.as_raw(),
                self.as_raw(),
                thumbnail,
                Some(thumbnail_done),
                data,
                id,
            )
        })
    }
    /// List saved playlists with independently owned names.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn playlists(
        &self,
        context: &Context,
        done: impl FnOnce(Result<Vec<Playlist>>) + 'static,
    ) -> Result<Request> {
        let scope = Rc::clone(&self.scope);
        context.submit(
            "playlists",
            move |result: Result<PlaylistEntries>| {
                done(result.and_then(|entries| {
                    entries.into_iter().map(|entry| entry.bind(&scope)).collect()
                }));
            },
            |data, id| unsafe {
                ffi::mc_library_list_playlists_async(
                    context.as_raw(),
                    self.as_raw(),
                    Some(playlists_done),
                    data,
                    id,
                )
            },
        )
    }
    /// Create a global playlist, retaining track order and duplicates.
    /// Use `create_source_playlist()` to restrict it to one source.
    /// Older servers return no ID on success. Refresh before retrying OutcomeUnknown.
    pub fn create_playlist(
        &self,
        context: &Context,
        name: &str,
        tracks: &[TrackId],
        done: impl FnOnce(Result<Option<PlaylistId>>) + 'static,
    ) -> Result<Request> {
        self.create_playlist_owned(context, name, tracks, None, done)
    }

    /// Create a playlist owned by one source from this library's source list.
    /// Every supplied track must belong to that source; the native library rejects
    /// a mixed batch before creating the playlist. Foreign source IDs are rejected
    /// before submission. Delivery runs once during context dispatch or shutdown.
    pub fn create_source_playlist(
        &self,
        context: &Context,
        source: &SourceId,
        name: &str,
        tracks: &[TrackId],
        done: impl FnOnce(Result<Option<PlaylistId>>) + 'static,
    ) -> Result<Request> {
        let source = source.in_scope(&self.scope)?;
        self.create_playlist_owned(context, name, tracks, Some(source), done)
    }

    fn create_playlist_owned(
        &self,
        context: &Context,
        name: &str,
        tracks: &[TrackId],
        source: Option<i32>,
        done: impl FnOnce(Result<Option<PlaylistId>>) + 'static,
    ) -> Result<Request> {
        if name.trim().is_empty() {
            return Err(Error::binding(
                ErrorKind::InvalidArgument,
                "create playlist",
                "playlist name cannot be empty",
            ));
        }
        let scope = Rc::clone(&self.scope);
        let tracks = self.raw_playlist_tracks(tracks)?;
        let name = c_string(name)?;
        let options = ffi::mc_playlist_create_options {
            name: name.as_ptr(),
            ownership: if source.is_some() {
                ffi::MC_PLAYLIST_SOURCE
            } else {
                ffi::MC_PLAYLIST_GLOBAL
            },
            source_id: source.unwrap_or(0),
        };
        context.submit(
            "create playlist",
            move |result: Result<i64>| {
                done(result.and_then(|id| {
                    if id == 0 {
                        Ok(None)
                    } else {
                        PlaylistId::new(id, &scope).map(Some)
                    }
                }));
            },
            |data, request| unsafe {
                ffi::mc_library_create_playlist_async(
                    context.as_raw(),
                    self.as_raw(),
                    &options,
                    tracks.as_ptr(),
                    tracks.len(),
                    Some(write_done),
                    data,
                    request,
                )
            },
        )
    }

    /// Replace the tracks of an existing playlist without renaming it.
    /// Refresh before retrying OutcomeUnknown.
    pub fn replace_playlist_tracks(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        tracks: &[TrackId],
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        self.save_playlist(context, playlist, "", tracks, move |result| done(result.map(|_| ())))
    }

    fn raw_playlist_tracks(&self, tracks: &[TrackId]) -> Result<Vec<i64>> {
        tracks.iter().map(|id| id.in_scope(&self.scope)).collect()
    }

    fn save_playlist(
        &self,
        context: &Context,
        playlist: i64,
        name: &str,
        tracks: &[TrackId],
        done: impl FnOnce(Result<i64>) + 'static,
    ) -> Result<Request> {
        let name = crate::error::c_string(name)?;
        let tracks = self.raw_playlist_tracks(tracks)?;
        context.submit("save playlist", done, |data, id| unsafe {
            ffi::mc_library_save_playlist_async(
                context.as_raw(),
                self.as_raw(),
                playlist,
                name.as_ptr(),
                tracks.as_ptr(),
                tracks.len(),
                Some(write_done),
                data,
                id,
            )
        })
    }
    /// Rename a playlist. For OutcomeUnknown, reread before retrying.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn rename_playlist(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        name: &str,
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        let name = crate::error::c_string(name)?;
        context.submit(
            "rename playlist",
            move |result: Result<i64>| done(result.map(|_| ())),
            |data, id| unsafe {
                ffi::mc_library_rename_playlist_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    name.as_ptr(),
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }
    /// Delete a saved playlist. For OutcomeUnknown, reread before retrying.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn delete_playlist(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        context.submit(
            "delete playlist",
            move |result: Result<i64>| done(result.map(|_| ())),
            |data, id| unsafe {
                ffi::mc_library_delete_playlist_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }
    /// Append tracks in order, retaining duplicates. For OutcomeUnknown, reread before retrying.
    /// Accepted callbacks run once during context dispatch or shutdown.
    pub fn append_playlist(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        tracks: &[TrackId],
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        let tracks = self.raw_playlist_tracks(tracks)?;
        context.submit(
            "append playlist",
            move |result: Result<i64>| done(result.map(|_| ())),
            |data, id| unsafe {
                ffi::mc_library_append_playlist_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    tracks.as_ptr(),
                    tracks.len(),
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }

    /// Replace a playlist with tracks from a snapshot, validating their library of origin.
    pub fn replace_playlist_from_tracks(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        tracks: &TrackList,
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        context.submit(
            "replace playlist tracks",
            move |result: Result<i64>| done(result.map(|_| ())),
            |data, id| unsafe {
                ffi::mc_library_save_playlist_from_tracks_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    c"".as_ptr(),
                    tracks.raw,
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }

    /// Append an ordered snapshot, validating its library of origin.
    pub fn append_tracks_to_playlist(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        tracks: &TrackList,
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        context.submit(
            "append playlist tracks",
            move |result: Result<i64>| done(result.map(|_| ())),
            |data, id| unsafe {
                ffi::mc_library_append_tracks_to_playlist_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    tracks.raw,
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }

    /// Move playlist rows to a gap in their original order.
    /// Reread the playlist before retrying an unknown outcome.
    pub fn move_playlist_rows(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        rows: &[usize],
        destination: usize,
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        context.submit(
            "move playlist rows",
            move |result: Result<i64>| done(result.map(|_| ())),
            |data, id| unsafe {
                ffi::mc_library_move_playlist_rows_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    rows.as_ptr(),
                    rows.len(),
                    destination,
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }

    /// Remove distinct playlist rows in one operation.
    pub fn remove_playlist_rows(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        rows: &[usize],
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        context.submit(
            "remove playlist rows",
            move |result: Result<i64>| done(result.map(|_| ())),
            |data, id| unsafe {
                ffi::mc_library_remove_playlist_rows_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    rows.as_ptr(),
                    rows.len(),
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }
}

impl TrackList {
    /// A track ID usable with any view of its originating library.
    pub fn track_id(&self, row: usize) -> Option<TrackId> {
        match &self.scope {
            Some(scope) => TrackId::new(self.id(row)?, scope).ok(),
            // playback supplies a list without a Rust library handle.
            None => self.track(row).ok()?.track_id().ok(),
        }
    }

    /// Copy rows in the supplied order, keeping duplicates and each track's library.
    /// An empty selection, an invalid row or a row without a library fails the whole call.
    pub fn copy_rows(&self, rows: &[usize]) -> Result<Self> {
        let mut raw = ptr::null_mut();
        check("copy track rows", unsafe {
            ffi::mc_track_list_copy_rows(self.raw, rows.as_ptr(), rows.len(), &mut raw)
        })?;
        let mut tracks = unsafe { Self::adopt(raw)? };
        tracks.scope.clone_from(&self.scope);
        Ok(tracks)
    }

    /// Number of tracks, including repeated IDs.
    pub fn len(&self) -> usize {
        unsafe { ffi::mc_track_list_get_count(self.raw) }
    }
    /// Whether the selection has no tracks.
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
    /// ID in this row's library, zero for an unresolved or display-only row,
    /// or None if the row is out of bounds. Use track_id for library operations.
    pub fn id(&self, row: usize) -> Option<i64> {
        (row < self.len()).then(|| unsafe { ffi::mc_track_list_get_id(self.raw, row) })
    }
    /// Iterate in selection order without allocating an ID vector.
    pub fn ids(&self) -> impl ExactSizeIterator<Item = i64> + '_ {
        (0..self.len()).map(|i| unsafe { ffi::mc_track_list_get_id(self.raw, i) })
    }
    /// Whether a grouped sort starts a new album at this row.
    pub fn starts_album(&self, row: usize) -> bool {
        unsafe { ffi::mc_track_list_starts_album(self.raw, row) }
    }
    /// Album group duration; zero for rows that do not begin a group.
    pub fn album_duration(&self, row: usize) -> std::time::Duration {
        std::time::Duration::from_secs(unsafe {
            ffi::mc_track_list_get_album_duration(self.raw, row)
        })
    }
    /// Retain a track identity independently of this selection.
    pub fn track(&self, row: usize) -> Result<TrackRef> {
        let mut raw = ptr::null_mut();
        check("get track", unsafe { ffi::mc_track_list_get_ref(self.raw, row, &mut raw) })?;
        unsafe { TrackRef::adopt(raw) }
    }
    /// Read current metadata on dispatch. Removed tracks keep their IDs but
    /// have no values. The accepted request retains this selection.
    pub fn read(
        &self,
        context: &Context,
        range: TrackRange<'_>,
        done: impl FnOnce(Result<TrackPage>) + 'static,
    ) -> Result<Request> {
        let mut strings = Vec::new();
        let keys = fields(&mut strings, range.fields)?;

        let range = ffi::mc_track_range {
            offset: range.offset,
            limit: range.limit,
            fields: keys.as_ptr(),
            field_count: keys.len(),
        };
        context.submit("read tracks", done, |data, id| unsafe {
            ffi::mc_track_list_read_async(
                context.as_raw(),
                self.raw,
                &range,
                Some(page_done),
                data,
                id,
            )
        })
    }
}

impl TrackRef {
    /// The scoped ID of this track, for use with a playlist in its library.
    pub fn track_id(&self) -> Result<TrackId> {
        self.library()?.track_id_from_raw(self.id())
    }

    /// ID in this track's library, not a globally unique ID.
    pub fn id(&self) -> i64 {
        unsafe { ffi::mc_track_ref_get_id(self.raw) }
    }
    /// Retain this track's originating library.
    pub fn library(&self) -> Result<Library> {
        let mut raw = ptr::null_mut();
        check("get track library", unsafe { ffi::mc_track_ref_get_library(self.raw, &mut raw) })?;
        unsafe { Library::adopt(raw) }
    }
    /// Read metadata on dispatch; a missing or hidden track returns NotFound.
    pub fn read(
        &self,
        context: &Context,
        keys: &[TrackField<'_>],
        done: impl FnOnce(Result<TrackPage>) + 'static,
    ) -> Result<Request> {
        let mut strings = Vec::new();
        let keys = fields(&mut strings, keys)?;
        context.submit("read track", done, |data, id| unsafe {
            ffi::mc_track_ref_read_async(
                context.as_raw(),
                self.raw,
                keys.as_ptr(),
                keys.len(),
                Some(page_done),
                data,
                id,
            )
        })
    }
    /// Set a rating from zero to five; zero clears it. Completes on dispatch.
    pub fn set_rating(
        &self,
        context: &Context,
        rating: u32,
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        context.submit("set rating", done, |data, id| unsafe {
            ffi::mc_track_set_rating_async(
                context.as_raw(),
                self.raw,
                rating,
                Some(rating_done),
                data,
                id,
            )
        })
    }
}

impl TrackPage {
    /// Total matching tracks, including tracks outside this page.
    pub fn total(&self) -> usize {
        unsafe { ffi::mc_track_page_get_total(self.raw) }
    }

    /// Number of metadata rows returned.
    pub fn len(&self) -> usize {
        unsafe { ffi::mc_track_page_get_count(self.raw) }
    }
    /// Whether this page has no rows.
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
    /// Number of requested metadata keys.
    pub fn field_count(&self) -> usize {
        unsafe { ffi::mc_track_page_get_field_count(self.raw) }
    }
    /// A requested key, without copying. Invalid indices return None.
    pub fn field_name(&self, field: usize) -> Result<Option<&str>> {
        unsafe { string(ffi::mc_track_page_get_field_name(self.raw, field)) }
    }
    /// Find a requested key by name without allocating or copying strings.
    pub fn field_index(&self, key: TrackField<'_>) -> Result<Option<usize>> {
        for field in 0..self.field_count() {
            if self.field_name(field)? == Some(key.as_str()) {
                return Ok(Some(field));
            }
        }

        Ok(None)
    }

    /// A view into this page, or None for an invalid row.
    pub fn row(&self, index: usize) -> Option<TrackRow<'_>> {
        (index < self.len()).then_some(TrackRow {
            page: self,
            index,
        })
    }
    /// Iterate rows without copying their metadata.
    pub fn rows(&self) -> impl ExactSizeIterator<Item = TrackRow<'_>> {
        (0..self.len()).map(|index| TrackRow {
            page: self,
            index,
        })
    }
}

/// A view into a page. Copying it copies no strings. It cannot outlive its page.
///
/// ```compile_fail
/// # fn invalid(page: musikcore::TrackPage) {
/// let row = page.row(0).unwrap();
/// drop(page);
/// println!("{:?}", row.get(0));
/// # }
/// ```
#[derive(Clone, Copy)]
pub struct TrackRow<'a> {
    page: &'a TrackPage,
    index: usize,
}

impl<'a> TrackRow<'a> {
    /// ID in the page's originating library.
    pub fn id(self) -> i64 {
        unsafe { ffi::mc_track_page_get_id(self.page.raw, self.index) }
    }
    /// First value of a key. Missing is None; empty text is Some("").
    pub fn get(self, field: usize) -> Result<Option<&'a str>> {
        self.value(field, 0)
    }
    /// Read the first value by metadata key, rather than its requested position.
    /// A missing value returns None. A key outside the projection returns
    /// InvalidArgument. An explicitly empty value returns Some("").
    pub fn get_named(self, key: TrackField<'_>) -> Result<Option<&'a str>> {
        let field = self.require_field(key)?;
        self.get(field)
    }

    /// Iterate all values of a projected key without copying, or get an
    /// empty iterator when a projected field has no values for this row.
    /// A key outside the projection returns InvalidArgument.
    pub fn values_named(
        self,
        key: TrackField<'_>,
    ) -> Result<impl ExactSizeIterator<Item = Result<&'a str>>> {
        let field = self.require_field(key)?;
        Ok((0..self.value_count(field)).map(move |index| {
            self.value(field, index)?.ok_or_else(|| {
                Error::binding(ErrorKind::InvalidResponse, "read metadata", "missing native value")
            })
        }))
    }

    fn require_field(self, key: TrackField<'_>) -> Result<usize> {
        self.page.field_index(key)?.ok_or_else(|| {
            Error::binding(ErrorKind::InvalidArgument, "read metadata", "field was not projected")
        })
    }

    /// Number of values for a key; zero means missing or invalid.
    pub fn value_count(self, field: usize) -> usize {
        unsafe { ffi::mc_track_page_get_value_count(self.page.raw, self.index, field) }
    }
    /// Read one value without copying. Invalid indices return None.
    pub fn value(self, field: usize, value: usize) -> Result<Option<&'a str>> {
        unsafe { string(ffi::mc_track_page_get_string_at(self.page.raw, self.index, field, value)) }
    }
}
