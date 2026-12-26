use crate::subscriptions::Registration;
use crate::{Context, Result, error::check, ffi};
use std::{cell::Cell, ffi::c_void, marker::PhantomData, ptr, rc::Rc};

/// State of a URI player's transport.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PlayerState {
    /// The transport or service is stopped.
    Stopped,
    /// Audio is being opened or buffered.
    Buffering,
    /// Audio playback is active.
    Playing,
    /// Playback is paused.
    Paused,
    /// Playback or a scan has completed.
    Finished,
    /// The operation or connection failed.
    Failed,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

impl PlayerState {
    fn from_raw(value: u32) -> Self {
        match value {
            ffi::MC_PLAYER_STOPPED => Self::Stopped,
            ffi::MC_PLAYER_BUFFERING => Self::Buffering,
            ffi::MC_PLAYER_PLAYING => Self::Playing,
            ffi::MC_PLAYER_PAUSED => Self::Paused,
            ffi::MC_PLAYER_FINISHED => Self::Finished,
            ffi::MC_PLAYER_FAILED => Self::Failed,
            other => Self::Unknown(other),
        }
    }
}

/// A copied player snapshot. Positions are in seconds and volume is 0–1.
/// A nonpositive native duration becomes None rather than a sentinel number.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct PlayerSnapshot {
    /// Current transport state.
    pub state: PlayerState,
    /// Playback position or pending seek position in seconds.
    pub position: f64,
    /// Track duration in seconds, or None when unknown.
    pub duration: Option<f64>,
    /// Output volume from zero to one.
    pub volume: f64,
}

impl From<ffi::mc_player_snapshot> for PlayerSnapshot {
    fn from(value: ffi::mc_player_snapshot) -> Self {
        Self {
            state: PlayerState::from_raw(value.state),
            position: value.position,
            duration: (value.duration > 0.0).then_some(value.duration),
            volume: value.volume,
        }
    }
}

unsafe extern "C" fn changed(data: *mut c_void, raw: *const ffi::mc_player_event) {
    if unsafe { (*raw).type_ } != ffi::MC_PLAYER_STATE_CHANGED {
        return;
    }
    unsafe {
        (&*data.cast::<Cell<Option<PlayerSnapshot>>>()).set(Some((*raw).payload.snapshot.into()));
    }
}

/// A URI player independent of libraries and indexing. Requires plugin services.
/// Move-only, not Clone, Copy, Send, or Sync. Drop stops its workers. A player
/// can outlive Context shutdown, but transport calls then return NotFound.
/// Multiple players own independent transports; this is not an audio mixer.
pub struct Player {
    subscription: Registration,
    raw: *mut ffi::mc_player,
    notification: Box<Cell<Option<PlayerSnapshot>>>,
    _thread: PhantomData<Rc<()>>,
}

impl Player {
    fn ensure_open(&self) -> Result<()> {
        if self.raw.is_null() {
            return Err(crate::Error::binding(
                crate::ErrorKind::Closed,
                "access player",
                "player is closed",
            ));
        }
        Ok(())
    }

    /// Create a stopped player. No library or indexer is needed.
    pub fn new(context: &Context) -> Result<Self> {
        let mut player = Self {
            subscription: Registration::default(),
            raw: ptr::null_mut(),
            notification: Box::new(Cell::new(None)),
            _thread: PhantomData,
        };
        check("create player", unsafe {
            ffi::mc_player_create(context.as_raw(), &mut player.raw)
        })?;
        check("observe player", unsafe {
            ffi::mc_player_register_listener(
                player.raw,
                Some(changed),
                ptr::from_ref(player.notification.as_ref()).cast_mut().cast(),
                &mut player.subscription.0,
            )
        })?;
        Ok(player)
    }
    /// Accept a path or URI for asynchronous opening. A later open failure
    /// appears as PlayerState::Failed, rather than a synchronous error here.
    pub fn play(&mut self, uri: &str) -> Result<()> {
        self.ensure_open()?;

        let uri = crate::error::c_string(uri)?;
        check("play URI", unsafe { ffi::mc_player_play_uri(self.raw, uri.as_ptr()) })?;
        self.notification.take();
        Ok(())
    }
    /// Read the current transport state without waiting for a notification.
    pub fn snapshot(&self) -> Result<PlayerSnapshot> {
        self.ensure_open()?;

        let mut snapshot = ffi::mc_player_snapshot::default();
        check("read player", unsafe { ffi::mc_player_get_snapshot(self.raw, &mut snapshot) })?;
        Ok(snapshot.into())
    }
    /// Take the latest state delivered during Context::dispatch. Changes may
    /// coalesce; this is a current snapshot rather than a lossless event log.
    pub fn take_notification(&self) -> Option<PlayerSnapshot> {
        self.notification.take()
    }
    /// Pause an active track.
    pub fn pause(&mut self) -> Result<()> {
        self.ensure_open()?;

        check("pause", unsafe { ffi::mc_player_pause(self.raw) })
    }
    /// Resume a paused track.
    pub fn resume(&mut self) -> Result<()> {
        self.ensure_open()?;

        check("resume", unsafe { ffi::mc_player_resume(self.raw) })
    }
    /// Stop playback and wait for this player's work to settle.
    pub fn stop(&mut self) -> Result<()> {
        self.ensure_open()?;

        check("stop", unsafe { ffi::mc_player_stop(self.raw) })
    }
    /// Seek to an offset from the start of the track. Seeking resumes playback.
    pub fn seek(&mut self, position: std::time::Duration) -> Result<()> {
        self.ensure_open()?;

        check("seek", unsafe { ffi::mc_player_seek(self.raw, position.as_secs_f64()) })
    }
    /// Set a finite volume between zero and one.
    pub fn set_volume(&mut self, volume: crate::Volume) -> Result<()> {
        self.ensure_open()?;

        check("set volume", unsafe { ffi::mc_player_set_volume(self.raw, volume.fraction()) })
    }
    /// Close explicitly to observe a native teardown error. Repeated closes succeed.
    pub fn close(&mut self) -> Result<()> {
        check("destroy player", unsafe { ffi::mc_player_destroy(&mut self.raw) })
    }
    /// Access the native player without transferring ownership.
    pub fn as_raw(&self) -> *mut ffi::mc_player {
        self.raw
    }
}

impl Drop for Player {
    fn drop(&mut self) {
        if unsafe { ffi::mc_player_destroy(&mut self.raw) } != 0 {
            std::process::abort();
        }
    }
}
