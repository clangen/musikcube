use crate::subscriptions::Registration;
use crate::{
    Context, Error, ErrorKind, Result, TrackList, TrackPage, TrackRef,
    error::check,
    ffi,
    library::{handle, slice},
};
use std::{
    cell::{Cell, RefCell},
    ffi::c_void,
    ptr,
};

handle!(PlaybackHandle, mc_playback, mc_playback_destroy, "Internal playback handle.");
handle!(
    PlayQueue,
    mc_play_queue,
    mc_play_queue_destroy,
    "An immutable queue snapshot. Its rows stay valid after playback changes."
);
/// Whether the playback service is stopped, paused, prepared, or playing.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PlaybackTransportState {
    /// The transport or service is stopped.
    Stopped,
    /// Playback is paused.
    Paused,
    /// A track is prepared but playback has not started.
    Prepared,
    /// Audio playback is active.
    Playing,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

impl PlaybackTransportState {
    fn from_raw(raw: u32) -> Self {
        match raw {
            ffi::MC_PLAYBACK_STOPPED => Self::Stopped,
            ffi::MC_PLAYBACK_PAUSED => Self::Paused,
            ffi::MC_PLAYBACK_PREPARED => Self::Prepared,
            ffi::MC_PLAYBACK_PLAYING => Self::Playing,
            other => Self::Unknown(other),
        }
    }
}

/// State of the active audio stream.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum StreamState {
    /// The transport or service is stopped.
    Stopped,
    /// Audio is being opened or buffered.
    Buffering,
    /// Audio buffering completed.
    Buffered,
    /// Audio playback is active.
    Playing,
    /// The current stream is near its end.
    AlmostDone,
    /// Playback or a scan has completed.
    Finished,
    /// The stream has been released.
    Destroyed,
    /// The audio source could not be opened.
    OpenFailed,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

impl StreamState {
    fn from_raw(raw: u32) -> Self {
        match raw {
            ffi::MC_PLAYBACK_STREAM_STOPPED => Self::Stopped,
            ffi::MC_PLAYBACK_STREAM_BUFFERING => Self::Buffering,
            ffi::MC_PLAYBACK_STREAM_BUFFERED => Self::Buffered,
            ffi::MC_PLAYBACK_STREAM_PLAYING => Self::Playing,
            ffi::MC_PLAYBACK_STREAM_ALMOST_DONE => Self::AlmostDone,
            ffi::MC_PLAYBACK_STREAM_FINISHED => Self::Finished,
            ffi::MC_PLAYBACK_STREAM_DESTROYED => Self::Destroyed,
            ffi::MC_PLAYBACK_STREAM_OPEN_FAILED => Self::OpenFailed,
            other => Self::Unknown(other),
        }
    }
}

/// How the queue repeats.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum RepeatMode {
    /// Do not repeat.
    Off,
    /// Repeat the current track.
    Track,
    /// The whole queue.
    List,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

impl RepeatMode {
    fn from_raw(raw: u32) -> Self {
        match raw {
            ffi::MC_PLAYBACK_REPEAT_OFF => Self::Off,
            ffi::MC_PLAYBACK_REPEAT_TRACK => Self::Track,
            ffi::MC_PLAYBACK_REPEAT_LIST => Self::List,
            other => Self::Unknown(other),
        }
    }
}

/// Where to put a track or selection in the queue.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum TrackAction {
    /// Replace the queue and start this track.
    PlayNow,
    /// Insert after the retained playback position, or append when absent.
    PlayNext,
    /// Insert at the end.
    Append,
    /// Insert at the beginning.
    Prepend,
}

impl TrackAction {
    fn raw(self) -> u32 {
        match self {
            Self::PlayNow => ffi::MC_PLAYBACK_TRACK_PLAY_NOW,
            Self::PlayNext => ffi::MC_PLAYBACK_TRACK_PLAY_NEXT,
            Self::Append => ffi::MC_PLAYBACK_TRACK_APPEND,
            Self::Prepend => ffi::MC_PLAYBACK_TRACK_PREPEND,
        }
    }
}

/// Where to insert an ordered selection without replacing the queue.
/// To replace the queue and start playback, use Playback::play instead.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum InsertPosition {
    /// Insert after the retained row, or append when no row is retained.
    PlayNext,
    /// Insert at the end of the queue.
    Append,
    /// Insert at the beginning of the queue.
    Prepend,
}

impl InsertPosition {
    fn raw(self) -> u32 {
        match self {
            Self::PlayNext => ffi::MC_PLAYBACK_TRACK_PLAY_NEXT,
            Self::Append => ffi::MC_PLAYBACK_TRACK_APPEND,
            Self::Prepend => ffi::MC_PLAYBACK_TRACK_PREPEND,
        }
    }
}

/// A change to reread after dispatch. Repeated events may coalesce.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PlaybackEvent {
    /// The active or buffering track changed.
    Track,
    /// Transport state changed.
    State,
    /// Audio stream state changed.
    Stream,
    /// Playback position changed.
    Position,
    /// Output volume or mute state changed.
    Volume,
    /// Repeat or shuffle mode changed.
    Mode,
    /// The playback destination or its availability changed.
    Target,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

impl PlaybackEvent {
    fn from_raw(raw: ffi::mc_playback_event_type) -> Self {
        match raw {
            ffi::MC_PLAYBACK_CHANGED_TRACK => Self::Track,
            ffi::MC_PLAYBACK_CHANGED_STATE => Self::State,
            ffi::MC_PLAYBACK_CHANGED_STREAM => Self::Stream,
            ffi::MC_PLAYBACK_CHANGED_POSITION => Self::Position,
            ffi::MC_PLAYBACK_CHANGED_VOLUME => Self::Volume,
            ffi::MC_PLAYBACK_CHANGED_TARGET => Self::Target,
            ffi::MC_PLAYBACK_CHANGED_MODE => Self::Mode,
            other => Self::Unknown(u32::from_ne_bytes(other.to_ne_bytes())),
        }
    }
}

/// State of the playback service. Position and duration are in seconds. Volume ranges from zero to one.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PlaybackState {
    /// Current transport state.
    pub transport_state: PlaybackTransportState,
    /// Playback position or pending seek position in seconds.
    pub position: f64,
    /// Track duration in seconds, or None when unknown.
    pub duration: Option<f64>,
    /// Output volume from zero to one.
    pub volume: f64,
    /// Whether output is muted.
    pub muted: bool,
    /// Current audio stream state.
    pub stream: StreamState,
    /// Current queue repeat mode.
    pub repeat: RepeatMode,
    /// Whether the queue is shuffled.
    pub shuffled: bool,
    /// Whether the active track includes nondefault replay gain or peak metadata.
    pub has_replay_gain: bool,
}

/// A finite volume fraction from zero (silent) to one (full volume).
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Volume(f64);

impl Volume {
    /// Validate a normalized volume fraction.
    pub fn new(fraction: f64) -> Result<Self> {
        if !(0.0..=1.0).contains(&fraction) {
            return Err(Error::binding(
                ErrorKind::InvalidArgument,
                "set volume",
                "volume must be a finite fraction between zero and one",
            ));
        }
        Ok(Self(fraction))
    }

    /// The normalized fraction passed to the native player.
    pub fn fraction(self) -> f64 {
        self.0
    }
}

/// A transport operation. Values travel with commands, using units and bounds
/// appropriate for the operation.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum PlaybackCommand {
    /// Toggle between playing and paused.
    TogglePause,
    /// Stop playback.
    Stop,
    /// Advance to the next queued track.
    Next,
    /// Return to the previous queued track.
    Previous,
    /// Seek backward by the configured step.
    SeekBack,
    /// Seek forward by the configured step.
    SeekForward,
    /// Seek backward by a fraction of the track.
    SeekBackProportional,
    /// Seek forward by a fraction of the track.
    SeekForwardProportional,
    /// Increase output volume.
    VolumeUp,
    /// Decrease output volume.
    VolumeDown,
    /// Toggle output mute.
    ToggleMute,
    /// Cycle repeat modes.
    ToggleRepeat,
    /// Toggle queue shuffle.
    ToggleShuffle,
    /// Pause playback.
    Pause,
    /// Resume paused playback.
    Resume,
    /// Seek to the supplied offset from the start of the track.
    SeekTo(std::time::Duration),
    /// Set output volume to the supplied fraction from zero to one.
    SetVolume(Volume),
}

struct Notifications {
    events: RefCell<Vec<PlaybackEvent>>,
    queue: Cell<bool>,
}

unsafe extern "C" fn event(data: *mut c_void, raw: *const ffi::mc_playback_event) {
    let kind = unsafe { (*raw).type_ };
    unsafe { &*data.cast::<Notifications>() }
        .events
        .borrow_mut()
        .push(PlaybackEvent::from_raw(kind));
}

unsafe extern "C" fn queue_changed(data: *mut c_void, raw: *const ffi::mc_play_queue_event) {
    if unsafe { (*raw).type_ } != ffi::MC_PLAY_QUEUE_CHANGED {
        return;
    }
    unsafe { &*data.cast::<Notifications>() }.queue.set(true);
}

/// A handle to the context's selected playback service. Not Clone, Copy, Send, or Sync.
/// Dropping it removes its subscriptions but does not stop playback. After
/// context shutdown operations return NotFound and the handle remains droppable.
pub struct Playback {
    changes: Registration,
    queue_changes: Registration,
    handle: PlaybackHandle,
    notifications: Box<Notifications>,
}

/// Select where the application plays audio.
pub enum PlaybackDestination<'a> {
    /// Play on this device.
    Local,
    /// Control the chosen server, or the configured server when omitted.
    Remote(Option<&'a crate::Library>),
}

/// Reachability of the selected playback destination.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PlaybackAvailability {
    /// No player is available.
    Unavailable,
    /// Connecting to the server.
    Connecting,
    /// The player accepts commands.
    Ready,
    /// A value from a newer SDK.
    Unknown(u32),
}

/// Current playback destination, connectivity and last native result.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct PlaybackStatus {
    /// Whether commands target the remote server.
    pub remote: bool,
    /// Current connectivity.
    pub availability: PlaybackAvailability,
    /// Native status explaining availability.
    pub result: i32,
}

impl Context {
    /// Select the destination for existing and future playback handles.
    pub fn configure_playback_destination(
        &self,
        destination: PlaybackDestination<'_>,
    ) -> Result<()> {
        self.ensure_running()?;
        let (kind, library) = match destination {
            PlaybackDestination::Local => (ffi::MC_PLAYBACK_DESTINATION_LOCAL, ptr::null_mut()),
            PlaybackDestination::Remote(server) => (
                ffi::MC_PLAYBACK_DESTINATION_REMOTE,
                server.map_or(ptr::null_mut(), |lib| lib.as_raw()),
            ),
        };
        check("configure playback destination", unsafe {
            ffi::mc_context_configure_playback_destination(self.as_raw(), kind, library)
        })
    }

    /// Open the selected playback service.
    pub fn playback(&self) -> Result<Playback> {
        let mut raw = ptr::null_mut();
        check("open playback", unsafe { ffi::mc_context_get_playback(self.as_raw(), &mut raw) })?;

        let mut playback = Playback {
            changes: Registration::default(),
            queue_changes: Registration::default(),
            handle: unsafe { PlaybackHandle::adopt(raw)? },
            notifications: Box::new(Notifications {
                events: RefCell::new(Vec::new()),
                queue: Cell::new(false),
            }),
        };
        let data = ptr::from_mut(playback.notifications.as_mut()).cast();
        check("observe playback", unsafe {
            ffi::mc_playback_register_listener(
                raw,
                Some(event),
                data,
                ptr::null(),
                0,
                &mut playback.changes.0,
            )
        })?;
        check("observe queue", unsafe {
            ffi::mc_play_queue_register_listener(
                raw,
                Some(queue_changed),
                data,
                &mut playback.queue_changes.0,
            )
        })?;
        Ok(playback)
    }
}

impl Playback {
    /// Sample the destination and its availability without waiting for network I/O.
    pub fn status(&self) -> Result<PlaybackStatus> {
        let mut native = ffi::mc_playback_status::default();
        check("read playback status", unsafe {
            ffi::mc_playback_get_status(self.handle.raw, &mut native)
        })?;
        Ok(PlaybackStatus {
            remote: native.destination == ffi::MC_PLAYBACK_DESTINATION_REMOTE,
            availability: match native.availability {
                ffi::MC_PLAYBACK_UNAVAILABLE => PlaybackAvailability::Unavailable,
                ffi::MC_PLAYBACK_CONNECTING => PlaybackAvailability::Connecting,
                ffi::MC_PLAYBACK_READY => PlaybackAvailability::Ready,
                value => PlaybackAvailability::Unknown(value),
            },
            result: native.result,
        })
    }

    /// Read current transport state without querying the library.
    pub fn state(&self) -> Result<PlaybackState> {
        let mut value = ffi::mc_playback_state::default();
        check("read playback", unsafe { ffi::mc_playback_get_state(self.handle.raw, &mut value) })?;
        Ok(PlaybackState {
            transport_state: PlaybackTransportState::from_raw(value.transport_state),
            position: value.position,
            duration: (value.duration > 0.0).then_some(value.duration),
            volume: value.volume,
            muted: value.muted,
            stream: StreamState::from_raw(value.stream),
            repeat: RepeatMode::from_raw(value.repeat),
            shuffled: value.shuffled,
            has_replay_gain: value.has_replay_gain,
        })
    }
    /// Take transport changes delivered during context dispatch.
    pub fn take_events(&self) -> Vec<PlaybackEvent> {
        self.notifications.events.take()
    }
    /// Take the queue-change flag delivered during dispatch.
    pub fn take_queue_changed(&self) -> bool {
        self.notifications.queue.replace(false)
    }
    /// Apply a transport operation on this thread.
    pub fn control(&mut self, command: PlaybackCommand) -> Result<()> {
        let playback = self.handle.raw;
        let operation = match command {
            PlaybackCommand::SeekTo(position) => {
                return check("seek playback", unsafe {
                    ffi::mc_playback_seek(playback, position.as_secs_f64())
                });
            }
            PlaybackCommand::SetVolume(volume) => {
                return check("set playback volume", unsafe {
                    ffi::mc_playback_set_volume(playback, volume.fraction())
                });
            }
            PlaybackCommand::TogglePause => ffi::MC_PLAYBACK_TOGGLE_PAUSE,
            PlaybackCommand::Stop => ffi::MC_PLAYBACK_STOP,
            PlaybackCommand::Next => ffi::MC_PLAYBACK_NEXT,
            PlaybackCommand::Previous => ffi::MC_PLAYBACK_PREVIOUS,
            PlaybackCommand::SeekBack => ffi::MC_PLAYBACK_SEEK_BACK,
            PlaybackCommand::SeekForward => ffi::MC_PLAYBACK_SEEK_FORWARD,
            PlaybackCommand::SeekBackProportional => ffi::MC_PLAYBACK_SEEK_BACK_PROPORTIONAL,
            PlaybackCommand::SeekForwardProportional => ffi::MC_PLAYBACK_SEEK_FORWARD_PROPORTIONAL,
            PlaybackCommand::VolumeUp => ffi::MC_PLAYBACK_VOLUME_UP,
            PlaybackCommand::VolumeDown => ffi::MC_PLAYBACK_VOLUME_DOWN,
            PlaybackCommand::ToggleMute => ffi::MC_PLAYBACK_TOGGLE_MUTE,
            PlaybackCommand::ToggleRepeat => ffi::MC_PLAYBACK_TOGGLE_REPEAT,
            PlaybackCommand::ToggleShuffle => ffi::MC_PLAYBACK_TOGGLE_SHUFFLE,
            PlaybackCommand::Pause => ffi::MC_PLAYBACK_PAUSE,
            PlaybackCommand::Resume => ffi::MC_PLAYBACK_RESUME,
        };
        check("control playback", unsafe { ffi::mc_playback_control(playback, operation) })
    }
    /// Capture the ordered queue without changing playback.
    pub fn queue(&self) -> Result<PlayQueue> {
        let mut raw = ptr::null_mut();
        check("queue", unsafe { ffi::mc_playback_get_queue(self.handle.raw, &mut raw) })?;
        unsafe { PlayQueue::adopt(raw) }
    }
    /// Retain the active or buffering track. No active track returns NotFound.
    pub fn current_track(&self) -> Result<TrackRef> {
        let mut raw = ptr::null_mut();
        check("current track", unsafe {
            ffi::mc_playback_get_current_track(self.handle.raw, &mut raw)
        })?;
        unsafe { TrackRef::adopt(raw) }
    }
    /// Read already loaded metadata without library I/O.
    pub fn current_metadata(&self) -> Result<TrackPage> {
        let mut raw = ptr::null_mut();
        check("current metadata", unsafe {
            ffi::mc_playback_get_current_track_metadata(self.handle.raw, &mut raw)
        })?;
        unsafe { TrackPage::adopt(raw) }
    }
    /// Replace the queue and play the requested result row.
    pub fn play(&mut self, tracks: &TrackList, row: usize) -> Result<()> {
        check("play", unsafe { ffi::mc_playback_play_result(self.handle.raw, tracks.raw, row) })
    }
    /// Play or insert a track in its originating library.
    pub fn use_track(&mut self, track: &TrackRef, action: TrackAction) -> Result<()> {
        check("use track", unsafe {
            ffi::mc_playback_use_track(self.handle.raw, track.raw, action.raw())
        })
    }
    /// Replace queue rows without starting playback.
    pub fn replace_queue(&mut self, tracks: &TrackList) -> Result<()> {
        check("replace queue", unsafe {
            ffi::mc_playback_replace_queue(self.handle.raw, tracks.raw)
        })
    }
    /// Replace rows while retaining playback; row hints at the playing track.
    pub fn hot_swap_queue(&mut self, tracks: &TrackList, row: usize) -> Result<()> {
        check("hot swap queue", unsafe {
            ffi::mc_playback_hot_swap_queue(self.handle.raw, tracks.raw, row)
        })
    }
    /// Insert ordered tracks without replacing the queue or starting playback.
    pub fn insert(&mut self, tracks: &TrackList, position: InsertPosition) -> Result<()> {
        check("insert", unsafe {
            ffi::mc_playback_insert_result(self.handle.raw, tracks.raw, position.raw())
        })
    }
    /// Play a row in this snapshot. Stale snapshots return StaleSnapshot.
    pub fn play_row(&mut self, queue: &PlayQueue, row: usize) -> Result<()> {
        check("play row", unsafe {
            ffi::mc_playback_play_queue_entry(self.handle.raw, queue.raw, row)
        })
    }
    /// Move a row using a current snapshot; stale snapshots are rejected.
    pub fn move_row(&mut self, queue: &PlayQueue, from: usize, to: usize) -> Result<()> {
        check("move row", unsafe {
            ffi::mc_playback_queue_move(self.handle.raw, queue.raw, from, to)
        })
    }
    /// Remove a row using a current snapshot; stale snapshots are rejected.
    pub fn remove_row(&mut self, queue: &PlayQueue, row: usize) -> Result<()> {
        check("remove row", unsafe {
            ffi::mc_playback_queue_remove(self.handle.raw, queue.raw, row)
        })
    }
    /// Remove selected positions in increasing order from a current snapshot.
    /// Local edits take effect individually. Server queues must acknowledge each
    /// edit before the next one, so only one row can be submitted at a time.
    pub fn remove_rows(&mut self, queue: &PlayQueue, rows: &[usize]) -> Result<()> {
        let Some((&last, rest)) = rows.split_last() else {
            return Ok(());
        };
        if last >= queue.len() || rows.windows(2).any(|pair| pair[0] >= pair[1]) {
            return Err(Error::binding(
                ErrorKind::InvalidArgument,
                "remove rows",
                "Select distinct queue positions in increasing order.",
            ));
        }
        if !rest.is_empty() && self.status()?.remote {
            return Err(Error::binding(
                ErrorKind::Unsupported,
                "remove rows",
                "Remove one track at a time from a server queue.",
            ));
        }

        // Removing from the end preserves earlier positions, even with duplicates.
        self.remove_row(queue, last)?;
        let mut count = queue.len();
        for &row in rest.iter().rev() {
            count -= 1;
            let current = self.queue()?;
            if current.len() != count {
                return Err(Error::binding(
                    ErrorKind::StaleSnapshot,
                    "remove rows",
                    "The queue changed. Select tracks again.",
                ));
            }
            self.remove_row(&current, row)?;
        }
        Ok(())
    }

    /// Empty the queue.
    pub fn clear_queue(&mut self) -> Result<()> {
        check("clear queue", unsafe { ffi::mc_playback_queue_clear(self.handle.raw) })
    }
    /// Access the native handle without transferring ownership.
    pub fn as_raw(&self) -> *mut ffi::mc_playback {
        self.handle.as_raw()
    }
}

impl Drop for Playback {
    fn drop(&mut self) {
        unsafe {
            ffi::mc_playback_destroy(&mut self.handle.raw);
        }
    }
}

impl PlayQueue {
    /// Number of entries, including tracks whose library IDs are unavailable.
    pub fn len(&self) -> usize {
        unsafe { ffi::mc_play_queue_get_count(self.raw) }
    }
    /// Whether the snapshot contains any entries.
    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }
    /// Revision of the captured queue entries.
    pub fn revision(&self) -> u64 {
        unsafe { ffi::mc_play_queue_get_revision(self.raw) }
    }

    /// Return the queue’s IDs when every row belongs to one library. Mixed and display-only
    /// queues return an empty slice. Use len for size and tracks for row access.
    pub fn ids(&self) -> &[i64] {
        let mut count = 0;
        let raw = unsafe { ffi::mc_play_queue_get_ids(self.raw, &mut count) };
        /* the native owner guarantees a valid immutable array for this lifetime. */
        unsafe { slice(raw, count) }.expect("invalid queue returned by musikcore")
    }
    /// Compare row revisions; position-only changes do not change the rows.
    pub fn same_rows(&self, previous: &Self) -> bool {
        unsafe { ffi::mc_play_queue_same_entries(self.raw, previous.raw) }
    }
    /// Retain this snapshot's ordered selection and each row's library.
    pub fn tracks(&self) -> Result<TrackList> {
        let mut raw = ptr::null_mut();
        check("read queue tracks", unsafe { ffi::mc_play_queue_get_tracks(self.raw, &mut raw) })?;
        unsafe { TrackList::adopt(raw) }
    }
    /// Current row, or None if no track is active.
    pub fn current_row(&self) -> Option<usize> {
        let row = unsafe { ffi::mc_play_queue_get_current_index(self.raw) };
        (row != usize::MAX).then_some(row)
    }
    /// Remembered row, including after Stop.
    pub fn retained_row(&self) -> Option<usize> {
        let row = unsafe { ffi::mc_play_queue_get_retained_index(self.raw) };
        (row != usize::MAX).then_some(row)
    }
    /// Whether the captured queue order is shuffled.
    pub fn is_shuffled(&self) -> bool {
        unsafe { ffi::mc_play_queue_is_shuffled(self.raw) }
    }
}

/// How tracks are normalized using their stored replay gain metadata.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum ReplayGain {
    /// Do not apply replay gain normalization.
    Disabled,
    /// Normalize using each track's replay gain.
    Track,
    /// Normalize using the album's replay gain.
    Album,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

/// Gain settings applied to subsequent track loads, not the active track.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct GainSettings {
    /// Preamp adjustment in decibels.
    pub preamp_db: f64,
    /// How stored replay gain metadata is applied.
    pub replay_gain: ReplayGain,
}

impl Context {
    /// Read the configured preamp and replay gain mode.
    pub fn gain_settings(&self) -> Result<GainSettings> {
        self.ensure_running()?;

        let mut value = ffi::mc_playback_gain_settings::default();
        check("read gain", unsafe { ffi::mc_playback_get_gain_settings(&mut value) })?;
        Ok(GainSettings {
            preamp_db: value.preamp_db,
            replay_gain: match value.replay_gain {
                ffi::MC_REPLAY_GAIN_DISABLED => ReplayGain::Disabled,
                ffi::MC_REPLAY_GAIN_TRACK => ReplayGain::Track,
                ffi::MC_REPLAY_GAIN_ALBUM => ReplayGain::Album,
                v => ReplayGain::Unknown(v),
            },
        })
    }
    /// Persist finite preamp gain between -20 and +20 dB for future track loads.
    pub fn set_preamp(&self, decibels: f64) -> Result<()> {
        self.ensure_running()?;
        check("set preamp", unsafe { ffi::mc_playback_set_preamp(decibels) })
    }
    /// Persist a normalization mode for future track loads.
    pub fn set_replay_gain(&self, mode: ReplayGain) -> Result<()> {
        self.ensure_running()?;

        let mode = match mode {
            ReplayGain::Disabled => ffi::MC_REPLAY_GAIN_DISABLED,
            ReplayGain::Track => ffi::MC_REPLAY_GAIN_TRACK,
            ReplayGain::Album => ffi::MC_REPLAY_GAIN_ALBUM,
            ReplayGain::Unknown(_) => {
                return Err(crate::Error::binding(
                    crate::ErrorKind::InvalidArgument,
                    "set replay gain",
                    "unknown mode",
                ));
            }
        };
        check("set replay gain", unsafe { ffi::mc_playback_set_replay_gain(mode) })
    }
}
