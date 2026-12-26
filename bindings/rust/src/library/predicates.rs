//! Compose a query with the proposed owner's schema. Pass the same
//! PredicateScope to discovery and evaluation.
//!
//! ```
//! use musikcore::{Sort, predicates::*};
//! let query = TrackPredicateQuery {
//!     predicate: Predicate::Test {
//!         field: "rating".into(), comparison: Comparison::AtLeast, value: Value::Number(4),
//!     },
//!     order: Sort::LastPlayedAscending,
//!     max_tracks: Some(25),
//! };
//! ```

use super::*;
use crate::error::copy_c_string;

fn invalid(message: &'static str) -> Error {
    Error::binding(ErrorKind::InvalidResponse, "read track predicate", message)
}

/// Leaf comparisons advertised by the library.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(u32)]
pub enum Comparison {
    /// Equal to the operand.
    Equal = ffi::MC_PRED_EQ,
    /// Text contains the literal operand.
    Contains = ffi::MC_PRED_CONTAINS,
    /// Text begins with the operand.
    StartsWith = ffi::MC_PRED_STARTS_WITH,
    /// No value is present.
    Missing = ffi::MC_PRED_IS_MISSING,
    /// Strictly less than the operand.
    Less = ffi::MC_PRED_LT,
    /// Less than or equal to the operand.
    AtMost = ffi::MC_PRED_LE,
    /// Strictly greater than the operand.
    Greater = ffi::MC_PRED_GT,
    /// Greater than or equal to the operand.
    AtLeast = ffi::MC_PRED_GE,
    /// Earlier than a UTC timestamp.
    Before = ffi::MC_PRED_BEFORE,
    /// At or after a UTC timestamp.
    OnOrAfter = ffi::MC_PRED_ON_OR_AFTER,
    /// Within the last N days.
    InLastDays = ffi::MC_PRED_IN_LAST_DAYS,
    /// Earlier than N days ago.
    OlderThanDays = ffi::MC_PRED_OLDER_THAN_DAYS,
}

impl Comparison {
    fn read(value: u32) -> Result<Self> {
        match value {
            ffi::MC_PRED_EQ => Ok(Self::Equal),
            ffi::MC_PRED_CONTAINS => Ok(Self::Contains),
            ffi::MC_PRED_STARTS_WITH => Ok(Self::StartsWith),
            ffi::MC_PRED_IS_MISSING => Ok(Self::Missing),
            ffi::MC_PRED_LT => Ok(Self::Less),
            ffi::MC_PRED_LE => Ok(Self::AtMost),
            ffi::MC_PRED_GT => Ok(Self::Greater),
            ffi::MC_PRED_GE => Ok(Self::AtLeast),
            ffi::MC_PRED_BEFORE => Ok(Self::Before),
            ffi::MC_PRED_ON_OR_AFTER => Ok(Self::OnOrAfter),
            ffi::MC_PRED_IN_LAST_DAYS => Ok(Self::InLastDays),
            ffi::MC_PRED_OLDER_THAN_DAYS => Ok(Self::OlderThanDays),
            _ => Err(invalid("unknown Comparison")),
        }
    }
}

/// Input type and unit required for a comparison.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(u32)]
pub enum Operand {
    /// Requires no input.
    None = ffi::MC_OPERAND_NONE,
    /// Nonempty UTF-8 text.
    Text = ffi::MC_OPERAND_TEXT,
    /// Whole number.
    Integer = ffi::MC_OPERAND_INTEGER,
    /// Zero for unrated or one to five stars.
    Rating = ffi::MC_OPERAND_RATING,
    /// Duration in whole seconds.
    Seconds = ffi::MC_OPERAND_SECONDS,
    /// Unix timestamp in UTC seconds.
    UtcSeconds = ffi::MC_OPERAND_UTC_SECONDS,
    /// Positive number of 24-hour days.
    Days = ffi::MC_OPERAND_DAYS,
}

impl Operand {
    fn read(value: u32) -> Result<Self> {
        match value {
            ffi::MC_OPERAND_NONE => Ok(Self::None),
            ffi::MC_OPERAND_TEXT => Ok(Self::Text),
            ffi::MC_OPERAND_INTEGER => Ok(Self::Integer),
            ffi::MC_OPERAND_RATING => Ok(Self::Rating),
            ffi::MC_OPERAND_SECONDS => Ok(Self::Seconds),
            ffi::MC_OPERAND_UTC_SECONDS => Ok(Self::UtcSeconds),
            ffi::MC_OPERAND_DAYS => Ok(Self::Days),
            _ => Err(invalid("unknown Operand")),
        }
    }
}

/// Identifies the tests that apply to a field.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(u32)]
pub enum FieldType {
    /// Text metadata or a custom tag.
    Text = ffi::MC_PRED_FIELD_TEXT,
    /// Star rating.
    Rating = ffi::MC_PRED_FIELD_RATING,
    /// A nonnegative counter.
    Count = ffi::MC_PRED_FIELD_COUNT,
    /// Track length.
    Duration = ffi::MC_PRED_FIELD_DURATION,
    /// Absolute or relative time.
    Timestamp = ffi::MC_PRED_FIELD_TIMESTAMP,
}

impl FieldType {
    fn read(value: u32) -> Result<Self> {
        match value {
            ffi::MC_PRED_FIELD_TEXT => Ok(Self::Text),
            ffi::MC_PRED_FIELD_RATING => Ok(Self::Rating),
            ffi::MC_PRED_FIELD_COUNT => Ok(Self::Count),
            ffi::MC_PRED_FIELD_DURATION => Ok(Self::Duration),
            ffi::MC_PRED_FIELD_TIMESTAMP => Ok(Self::Timestamp),
            _ => Err(invalid("unknown FieldType")),
        }
    }
}

fn order(value: u32) -> Result<Sort> {
    match value {
        ffi::MC_TRACK_SEARCH_ALBUM => Ok(Sort::Album),
        ffi::MC_TRACK_SEARCH_TITLE => Ok(Sort::Title),
        ffi::MC_TRACK_SEARCH_ARTIST => Ok(Sort::Artist),
        ffi::MC_TRACK_SEARCH_DATE_ADDED_ASC => Ok(Sort::DateAddedAscending),
        ffi::MC_TRACK_SEARCH_DATE_ADDED_DESC => Ok(Sort::DateAddedDescending),
        ffi::MC_TRACK_SEARCH_DATE_UPDATED_ASC => Ok(Sort::DateUpdatedAscending),
        ffi::MC_TRACK_SEARCH_DATE_UPDATED_DESC => Ok(Sort::DateUpdatedDescending),
        ffi::MC_TRACK_SEARCH_LAST_PLAYED_ASC => Ok(Sort::LastPlayedAscending),
        ffi::MC_TRACK_SEARCH_LAST_PLAYED_DESC => Ok(Sort::LastPlayedDescending),
        ffi::MC_TRACK_SEARCH_RATING_ASC => Ok(Sort::RatingAscending),
        ffi::MC_TRACK_SEARCH_RATING_DESC => Ok(Sort::RatingDescending),
        ffi::MC_TRACK_SEARCH_PLAY_COUNT_ASC => Ok(Sort::PlayCountAscending),
        ffi::MC_TRACK_SEARCH_PLAY_COUNT_DESC => Ok(Sort::PlayCountDescending),
        ffi::MC_TRACK_SEARCH_GENRE => Ok(Sort::Genre),
        ffi::MC_TRACK_SEARCH_DURATION => Ok(Sort::Duration),
        _ => Err(invalid("unknown track order")),
    }
}

/// A field key and the type used to look up its comparisons.
#[derive(Debug, Clone)]
pub struct Field {
    /// Exact UTF-8 key including any tag: prefix.
    pub key: String,
    /// Field type used for test discovery.
    pub kind: FieldType,
}

/// One permitted comparison. Numeric bounds are inclusive.
#[derive(Debug, Clone, Copy)]
pub struct Test {
    /// Applicable field type.
    pub kind: FieldType,
    /// Supported operation.
    pub comparison: Comparison,
    /// Required input and unit.
    pub operand: Operand,
    /// Lowest allowed number.
    pub minimum: i64,
    /// Highest allowed number.
    pub maximum: i64,
}

/// Owned schema for building an editor. The first order is the default.
#[derive(Debug, Clone)]
pub struct TrackPredicateQuerySchema {
    /// Built-ins and discovered tags.
    pub fields: Vec<Field>,
    /// Fallback type for absent custom tags.
    pub custom_tag_type: FieldType,
    /// Available comparisons by field type.
    pub tests: Vec<Test>,
    /// Supported sort orders, default first.
    pub orders: Vec<Sort>,
}

impl TrackPredicateQuerySchema {
    /// Saved custom tags can outlive their last occurrence in this source.
    pub fn tests_for(&self, key: &str) -> impl Iterator<Item = &Test> {
        let kind =
            self.fields.iter().find(|field| field.key == key).map(|f| f.kind).or_else(|| {
                key.strip_prefix("tag:").filter(|tag| !tag.is_empty()).map(|_| self.custom_tag_type)
            });
        self.tests.iter().filter(move |t| Some(t.kind) == kind)
    }

    unsafe fn read(raw: &ffi::mc_track_predicate_query_schema) -> Result<Self> {
        let fields = unsafe { slice(raw.fields, raw.field_count)? }
            .iter()
            .map(|field| {
                Ok(Field {
                    key: unsafe { copy_c_string(field.key)? },
                    kind: FieldType::read(field.type_)?,
                })
            })
            .collect::<Result<Vec<_>>>()?;
        let tests = unsafe { slice(raw.tests, raw.test_count)? }
            .iter()
            .map(|test| {
                Ok(Test {
                    kind: FieldType::read(test.type_)?,
                    comparison: Comparison::read(test.op)?,
                    operand: Operand::read(test.operand)?,
                    minimum: test.minimum,
                    maximum: test.maximum,
                })
            })
            .collect::<Result<Vec<_>>>()?;
        let orders = unsafe { slice(raw.orders, raw.order_count)? }
            .iter()
            .copied()
            .map(order)
            .collect::<Result<Vec<_>>>()?;
        if fields.is_empty() || orders.is_empty() {
            return Err(invalid("empty schema"));
        }
        Ok(Self {
            fields,
            tests,
            orders,
            custom_tag_type: FieldType::read(raw.custom_tag_type)?,
        })
    }
}

/// A missing-value test has no operand. Numbers use the test's unit.
#[derive(Clone, Debug, Eq, PartialEq)]
pub enum Value {
    /// No operand, for a missing-value test.
    None,
    /// Literal text.
    Text(String),
    /// Whole number in the units specified by the test.
    Number(i64),
}

/// A condition or a logical combination. All and Any require children.
#[derive(Clone, Debug, Eq, PartialEq)]
pub enum Predicate {
    /// Every child must match.
    All(Vec<Self>),
    /// At least one child must match.
    Any(Vec<Self>),
    /// Invert a single condition.
    Not(Box<Self>),
    /// Every track owned by the selected source or library.
    MatchAll,
    /// Compare one field.
    Test {
        /// Exact field key.
        field: String,
        /// Leaf operation.
        comparison: Comparison,
        /// Operand required by this operation.
        value: Value,
    },
}

/// Sort matching tracks before applying the optional positive limit.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct TrackPredicateQuery {
    /// Root condition.
    pub predicate: Predicate,
    /// Sort before applying the limit.
    pub order: Sort,
    /// Maximum result length, or None for no limit.
    pub max_tracks: Option<u32>,
}

/// Name, owning source and rules saved together. None means global.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct SmartPlaylist {
    /// Display name.
    pub name: String,
    /// Owning source, or None for the whole library.
    pub source: Option<SourceId>,
    /// Rules, order and limit to persist.
    pub query: TrackPredicateQuery,
}

/// An editable snapshot. Keep the original version for optimistic updates.
#[derive(Clone, Debug)]
pub struct SmartPlaylistDefinition {
    id: PlaylistId,
    revision: u64,
    /// Editable contents to pass back on update.
    pub playlist: SmartPlaylist,
}

impl SmartPlaylistDefinition {
    /// Library-scoped ID of the saved playlist.
    pub fn id(&self) -> &PlaylistId {
        &self.id
    }
    /// Revision from the last read. Reread following a successful update.
    pub fn revision(&self) -> u64 {
        self.revision
    }
}

// Native nodes are in preorder. Keep strings alive through synchronous
// submission, then let the SDK own its copy for asynchronous evaluation.
#[derive(Default)]
struct NativeTree {
    nodes: Vec<ffi::mc_predicate_node>,
    strings: Vec<CString>,
}

impl NativeTree {
    fn encode(&mut self, query: &TrackPredicateQuery) -> Result<ffi::mc_track_predicate_query> {
        let argument =
            |message| Error::binding(ErrorKind::InvalidArgument, "track predicate", message);
        if query.max_tracks.is_some_and(|n| n == 0 || n > i32::MAX as u32) {
            return Err(argument("invalid track limit"));
        }
        let mut stack = vec![&query.predicate];
        while let Some(predicate) = stack.pop() {
            let mut node = ffi::mc_predicate_node::default();
            node.op = match predicate {
                Predicate::All(children) | Predicate::Any(children) => {
                    node.child_count =
                        children.len().try_into().map_err(|_| argument("too many children"))?;
                    stack.extend(children.iter().rev());
                    if matches!(predicate, Predicate::All(_)) {
                        ffi::MC_PRED_ALL
                    } else {
                        ffi::MC_PRED_ANY
                    }
                }
                Predicate::Not(child) => {
                    stack.push(child);
                    node.child_count = 1;
                    ffi::MC_PRED_NOT
                }
                Predicate::MatchAll => ffi::MC_PRED_MATCH_ALL,
                Predicate::Test {
                    field,
                    comparison,
                    value,
                } => {
                    if (*comparison == Comparison::Missing) != matches!(value, Value::None) {
                        return Err(argument("only a missing-value test takes no operand"));
                    }
                    node.field = store_text(&mut self.strings, field)?;
                    match value {
                        Value::Text(text) => node.text = store_text(&mut self.strings, text)?,
                        Value::Number(n) => node.number = *n,
                        Value::None => {}
                    }
                    *comparison as u32
                }
            };
            self.nodes.push(node);
        }
        Ok(ffi::mc_track_predicate_query {
            struct_size: size_of::<ffi::mc_track_predicate_query>() as u32,
            predicate: ffi::mc_track_predicate {
                nodes: self.nodes.as_ptr(),
                node_count: self.nodes.len(),
            },
            order: query.order.raw(),
            max_tracks: query.max_tracks.unwrap_or_default(),
        })
    }
}

impl TrackPredicateQuery {
    unsafe fn read(raw: &ffi::mc_track_predicate_query) -> Result<Self> {
        let nodes = unsafe { slice(raw.predicate.nodes, raw.predicate.node_count)? };
        // Reading in reverse lets us take each complete subtree off the stack
        // in its original sibling order, without trusting a recursion depth.
        let mut stack = Vec::new();
        for node in nodes.iter().rev() {
            let count = node.child_count as usize;
            if count > stack.len() {
                return Err(invalid("truncated predicate"));
            }
            let predicate = match node.op {
                ffi::MC_PRED_ALL | ffi::MC_PRED_ANY if count > 0 => {
                    let children = stack.drain(stack.len() - count..).rev().collect();
                    if node.op == ffi::MC_PRED_ALL {
                        Predicate::All(children)
                    } else {
                        Predicate::Any(children)
                    }
                }
                ffi::MC_PRED_NOT if count == 1 => Predicate::Not(Box::new(stack.pop().unwrap())),
                ffi::MC_PRED_MATCH_ALL if count == 0 => Predicate::MatchAll,
                _ if count == 0 => {
                    let comparison = Comparison::read(node.op)?;
                    let value = if comparison == Comparison::Missing {
                        Value::None
                    } else if node.text.is_null() {
                        Value::Number(node.number)
                    } else {
                        Value::Text(unsafe { copy_c_string(node.text)? })
                    };
                    Predicate::Test {
                        field: unsafe { copy_c_string(node.field)? },
                        comparison,
                        value,
                    }
                }
                _ => return Err(invalid("invalid predicate children")),
            };
            stack.push(predicate);
        }
        if stack.len() != 1 {
            return Err(invalid("expected one root"));
        }
        Ok(Self {
            predicate: stack.pop().unwrap(),
            order: order(raw.order)?,
            max_tracks: (raw.max_tracks != 0).then_some(raw.max_tracks),
        })
    }
}

unsafe extern "C" fn schema_done(
    code: i32,
    raw: *const ffi::mc_track_predicate_query_schema,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::finish(data, || {
            status(code, error, "predicate schema", || {
                TrackPredicateQuerySchema::read(
                    raw.as_ref().ok_or_else(|| invalid("missing schema"))?,
                )
            })
        })
    }
}

type DefinitionRow = (PlaylistRow, TrackPredicateQuery, u64);

unsafe extern "C" fn definition_done(
    code: i32,
    entry: *const ffi::mc_playlist_entry,
    raw: *const ffi::mc_track_predicate_query,
    revision: u64,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::<DefinitionRow>::finish(data, || {
            status(code, error, "smart playlist", || {
                let row =
                    PlaylistRow::read(entry.as_ref().ok_or_else(|| invalid("missing playlist"))?)?;
                if row.kind != PlaylistKind::Smart || revision == 0 {
                    return Err(invalid("invalid smart playlist version"));
                }
                let query = TrackPredicateQuery::read(
                    raw.as_ref().ok_or_else(|| invalid("missing query"))?,
                )?;
                Ok((row, query, revision))
            })
        })
    }
}

/// The browsing scope and the owner of a playlist may be different.
#[derive(Clone, Copy, Debug)]
pub enum PredicateScope<'a> {
    /// Follow the library's selected sources.
    Browsing,
    /// Match all sources, independent of the browsing scope.
    Global,
    /// Only match this source. Source zero means music files.
    Source(&'a SourceId),
}

impl PredicateScope<'_> {
    fn raw(self, library: &Library) -> Result<Option<ffi::mc_playlist_owner>> {
        match self {
            Self::Browsing => Ok(None),
            Self::Global => library.predicate_owner(None).map(Some),
            Self::Source(source) => library.predicate_owner(Some(source)).map(Some),
        }
    }
}

impl Library {
    fn predicate_owner(&self, source: Option<&SourceId>) -> Result<ffi::mc_playlist_owner> {
        Ok(ffi::mc_playlist_owner {
            ownership: if source.is_some() {
                ffi::MC_PLAYLIST_SOURCE
            } else {
                ffi::MC_PLAYLIST_GLOBAL
            },
            source_id: source.map(|s| s.in_scope(&self.scope)).transpose()?.unwrap_or_default(),
        })
    }

    /// Discover fields, tests and orders for the given owner. Copies the
    /// callback's borrowed data before returning control to the library.
    pub fn track_predicate_query_schema(
        &self,
        context: &Context,
        scope: PredicateScope<'_>,
        done: impl FnOnce(Result<TrackPredicateQuerySchema>) + 'static,
    ) -> Result<Request> {
        let owner = scope.raw(self)?;
        context.submit("predicate schema", done, |data, id| unsafe {
            ffi::mc_library_get_track_predicate_query_schema_async(
                context.as_raw(),
                self.as_raw(),
                owner.as_ref().map_or(ptr::null(), ptr::from_ref),
                Some(schema_done),
                data,
                id,
            )
        })
    }

    /// Evaluate a draft without saving it. The returned snapshot includes
    /// the limit. Use TrackList::len to count without reading metadata.
    pub fn open_track_predicate_query(
        &self,
        context: &Context,
        scope: PredicateScope<'_>,
        query: &TrackPredicateQuery,
        done: impl FnOnce(Result<TrackList>) + 'static,
    ) -> Result<Request> {
        let owner = scope.raw(self)?;
        let mut tree = NativeTree::default();
        let raw = tree.encode(query)?;
        self.submit_tracks(context, "evaluate track predicates", done, |data, id| unsafe {
            ffi::mc_library_open_track_predicate_query_async(
                context.as_raw(),
                self.as_raw(),
                owner.as_ref().map_or(ptr::null(), ptr::from_ref),
                &raw,
                Some(result_done),
                data,
                id,
            )
        })
    }

    /// Read the editable definition and its revision, independent of browsing scope.
    pub fn smart_playlist_definition(
        &self,
        context: &Context,
        playlist: &PlaylistId,
        done: impl FnOnce(Result<SmartPlaylistDefinition>) + 'static,
    ) -> Result<Request> {
        let playlist = playlist.in_scope(&self.scope)?;
        let scope = self.scope.clone();
        context.submit(
            "read smart playlist",
            move |result: Result<DefinitionRow>| {
                done(result.and_then(|(row, query, revision)| {
                    let Playlist {
                        id,
                        name,
                        source,
                        ..
                    } = row.bind(&scope)?;
                    Ok(SmartPlaylistDefinition {
                        id,
                        revision,
                        playlist: SmartPlaylist {
                            name,
                            source,
                            query,
                        },
                    })
                }))
            },
            |data, id| unsafe {
                ffi::mc_library_read_smart_playlist_definition_async(
                    context.as_raw(),
                    self.as_raw(),
                    playlist,
                    Some(definition_done),
                    data,
                    id,
                )
            },
        )
    }

    /// Save a new smart playlist. On OutcomeUnknown, reread before retrying.
    pub fn create_smart_playlist(
        &self,
        context: &Context,
        playlist: &SmartPlaylist,
        done: impl FnOnce(Result<PlaylistId>) + 'static,
    ) -> Result<Request> {
        self.write_smart(context, playlist, None, done)
    }

    /// Save changes to the read definition, including name and owner. A
    /// StaleSnapshot requires rereading before merging or retrying changes.
    pub fn update_smart_playlist(
        &self,
        context: &Context,
        definition: &SmartPlaylistDefinition,
        done: impl FnOnce(Result<PlaylistId>) + 'static,
    ) -> Result<Request> {
        let id = definition.id.in_scope(&self.scope)?;
        self.write_smart(context, &definition.playlist, Some((id, definition.revision)), done)
    }

    fn write_smart(
        &self,
        context: &Context,
        playlist: &SmartPlaylist,
        version: Option<(i64, u64)>,
        done: impl FnOnce(Result<PlaylistId>) + 'static,
    ) -> Result<Request> {
        let owner = self.predicate_owner(playlist.source.as_ref())?;
        let name = c_string(&playlist.name)?;
        let options = ffi::mc_playlist_create_options {
            name: name.as_ptr(),
            ownership: owner.ownership,
            source_id: owner.source_id,
        };
        let mut tree = NativeTree::default();
        let raw = tree.encode(&playlist.query)?;
        let scope = self.scope.clone();
        context.submit(
            "write smart playlist",
            move |result: Result<i64>| done(result.and_then(|id| PlaylistId::new(id, &scope))),
            |data, id| unsafe {
                if let Some((playlist_id, revision)) = version {
                    ffi::mc_library_update_smart_playlist_async(
                        context.as_raw(),
                        self.as_raw(),
                        playlist_id,
                        revision,
                        &options,
                        &raw,
                        Some(write_done),
                        data,
                        id,
                    )
                } else {
                    ffi::mc_library_create_smart_playlist_async(
                        context.as_raw(),
                        self.as_raw(),
                        &options,
                        &raw,
                        Some(write_done),
                        data,
                        id,
                    )
                }
            },
        )
    }

    /// Freeze an open result as a new global manual playlist. Membership
    /// and order come from the snapshot, including repeated occurrences.
    pub fn create_playlist_from_tracks(
        &self,
        context: &Context,
        name: &str,
        tracks: &TrackList,
        done: impl FnOnce(Result<PlaylistId>) + 'static,
    ) -> Result<Request> {
        let name = c_string(name)?;
        let scope = self.scope.clone();
        context.submit(
            "copy playlist",
            move |result: Result<i64>| done(result.and_then(|id| PlaylistId::new(id, &scope))),
            |data, id| unsafe {
                ffi::mc_library_save_playlist_from_tracks_async(
                    context.as_raw(),
                    self.as_raw(),
                    0,
                    name.as_ptr(),
                    tracks.raw,
                    Some(write_done),
                    data,
                    id,
                )
            },
        )
    }
}
