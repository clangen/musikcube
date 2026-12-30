use crate::subscriptions::Registration;
use crate::{
    Context, Library, Request, Result,
    context::{Panics, Pending},
    error::check,
    ffi,
    library::{handle, status},
};
use std::{ffi::c_void, ptr, rc::Rc};

/// Connection state, including a distinct version mismatch for client UI.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum RemoteState {
    /// No connection is active.
    Disconnected,
    /// A connection attempt is in progress.
    Connecting,
    /// The server connection is usable.
    Connected,
    /// The server rejected authentication.
    AuthenticationFailed,
    /// The server major/minor version is incompatible with this client.
    IncompatibleVersion,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

impl RemoteState {
    fn from_raw(raw: u32) -> Self {
        match raw {
            ffi::MC_REMOTE_DISCONNECTED => Self::Disconnected,
            ffi::MC_REMOTE_CONNECTING => Self::Connecting,
            ffi::MC_REMOTE_CONNECTED => Self::Connected,
            ffi::MC_REMOTE_AUTHENTICATION_FAILED => Self::AuthenticationFailed,
            ffi::MC_REMOTE_INCOMPATIBLE_VERSION => Self::IncompatibleVersion,
            other => Self::Unknown(other),
        }
    }
}

/// Server encoder for audio streamed to the local playback service.
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub enum RemoteEncoder {
    #[default]
    /// MPEG Layer III.
    Mp3,
    /// Opus.
    Opus,
    /// Ogg Vorbis.
    Vorbis,
    /// Lossless FLAC. The server chooses the bitrate.
    Flac,
    /// Advanced Audio Coding.
    Aac,
}

impl RemoteEncoder {
    fn raw(self) -> u32 {
        match self {
            RemoteEncoder::Mp3 => ffi::MC_REMOTE_TRANSCODER_MP3,
            RemoteEncoder::Opus => ffi::MC_REMOTE_TRANSCODER_OPUS,
            RemoteEncoder::Vorbis => ffi::MC_REMOTE_TRANSCODER_OGG,
            RemoteEncoder::Flac => ffi::MC_REMOTE_TRANSCODER_FLAC,
            RemoteEncoder::Aac => ffi::MC_REMOTE_TRANSCODER_AAC,
        }
    }
}

/// When to ask the server to transcode a track for local playback.
#[derive(Clone, Copy, Debug, Default, Eq, PartialEq)]
pub enum RemoteTranscoding {
    /// Stream the original file.
    #[default]
    Original,
    /// Transcode only if no installed decoder recognizes the extension.
    Unrecognized,
    /// Transcode every track.
    Always,
}

/// Connection settings copied when a session is created. Zero ports use the
/// server defaults. Passwords are deliberately omitted from Debug output.
#[derive(Default)]
pub struct RemoteSessionOptions<'a> {
    /// Server hostname or address. No URI scheme.
    pub host: &'a str,
    /// Authentication password, copied at creation or configuration.
    pub password: &'a str,
    /// Metadata port. Zero selects the native default for a remote client.
    pub websocket_port: u16,
    /// Audio HTTP port. Zero selects the native default for a remote client.
    pub http_port: u16,
    /// Use TLS for the metadata connection. False by default.
    pub websocket_tls: bool,
    /// Use TLS for audio requests. False by default.
    pub http_tls: bool,
    /// Allow an untrusted HTTP certificate while retaining hostname verification. False by default.
    pub allow_untrusted_http_certificate: bool,
    /// Maximum queued server queries. Zero selects the native default.
    pub max_pending_queries: u64,
    /// Requested encoding for local streaming. Defaults to original files.
    pub transcoding: RemoteTranscoding,
    /// Preferred encoder when transcoding is active.
    pub encoder: RemoteEncoder,
    /// Target bitrate in kbps (1–9998). Zero selects the server default of 128.
    pub bitrate_kbps: u32,
}
impl RemoteSessionOptions<'_> {
    pub(crate) fn raw(
        &self,
        host: &std::ffi::CStr,
        password: &std::ffi::CStr,
    ) -> ffi::mc_remote_session_options {
        let mode = match self.transcoding {
            RemoteTranscoding::Original => ffi::MC_REMOTE_TRANSCODE_ORIGINAL,
            RemoteTranscoding::Unrecognized => ffi::MC_REMOTE_TRANSCODE_UNRECOGNIZED,
            RemoteTranscoding::Always => ffi::MC_REMOTE_TRANSCODE_ALWAYS,
        };
        ffi::mc_remote_session_options {
            struct_size: size_of::<ffi::mc_remote_session_options>() as u32,
            host: host.as_ptr(),
            password: password.as_ptr(),
            websocket_port: self.websocket_port,
            http_port: self.http_port,
            websocket_tls: self.websocket_tls,
            http_tls: self.http_tls,
            http_tls_allow_untrusted_certificate: u32::from(self.allow_untrusted_http_certificate),
            max_pending_queries: self.max_pending_queries,
            transcode_mode: mode,
            transcoder_format: self.encoder.raw(),
            transcoder_bitrate_kbps: self.bitrate_kbps,
        }
    }
}

handle!(
    SessionHandle,
    mc_remote_session,
    mc_remote_session_destroy,
    "Internal remote session owner."
);
struct Observer {
    callback: Box<dyn Fn(RemoteState)>,
    panics: Panics,
}

unsafe extern "C" fn changed(data: *mut c_void, raw: *const ffi::mc_remote_session_event) {
    if unsafe { (*raw).type_ } != ffi::MC_REMOTE_SESSION_STATE_CHANGED {
        return;
    }
    let state = unsafe { (*raw).payload.state };
    let raw = data.cast::<Observer>();
    /* callbacks can remove or drop the session. keep their own storage alive
    until the current invocation returns, independent of that registration. */
    unsafe {
        Rc::increment_strong_count(raw);
    }
    let observer = unsafe { Rc::from_raw(raw) };
    observer.panics.run(|| (observer.callback)(RemoteState::from_raw(state)));
}

unsafe extern "C" fn connected(
    code: i32,
    state: u32,
    error: *const ffi::mc_error,
    data: *mut c_void,
) {
    unsafe {
        Pending::finish(data, || {
            status(code, error, "connect remote", || Ok(RemoteState::from_raw(state)))
        });
    }
}

/// An independent server connection. Not Clone, Copy, Send, or Sync. Drop
/// disconnects. It can outlive its dispatch Context.
/// Views follow this session across reconnects to the same database.
/// Retained track lists and references remain usable after such a reconnect.
pub struct RemoteSession {
    handle: SessionHandle,
}

impl RemoteSession {
    /// Create a connection without connecting yet or changing saved settings.
    pub fn new(options: RemoteSessionOptions<'_>) -> Result<Self> {
        let host = crate::error::c_string(options.host)?;
        let password = crate::error::c_string(options.password)?;
        let options = options.raw(&host, &password);
        let mut raw = ptr::null_mut();
        check("create remote", unsafe { ffi::mc_remote_session_create(&options, &mut raw) })?;
        Ok(Self {
            handle: unsafe { SessionHandle::adopt(raw)? },
        })
    }
    /// Read the latest state without dispatching callbacks.
    pub fn state(&self) -> RemoteState {
        RemoteState::from_raw(unsafe { ffi::mc_remote_session_state(self.handle.raw) })
    }
    /// Start connecting. Completion runs on context dispatch; cancellation
    /// cancels delivery, so call disconnect to also close the connection.
    pub fn connect(
        &mut self,
        context: &Context,
        done: impl FnOnce(Result<RemoteState>) + 'static,
    ) -> Result<Request> {
        context.submit("connect remote", done, |data, id| unsafe {
            ffi::mc_remote_session_connect_async(
                context.as_raw(),
                self.handle.raw,
                Some(connected),
                data,
                id,
            )
        })
    }
    /// Close the connection. Browsing views retain their filters while offline.
    pub fn disconnect(&mut self) -> Result<()> {
        check("disconnect remote", unsafe { ffi::mc_remote_session_disconnect(self.handle.raw) })
    }
    /// Open the connected library. It supports the same operations as local libraries.
    pub fn library(&self) -> Result<Library> {
        let mut raw = ptr::null_mut();
        check("open remote library", unsafe {
            ffi::mc_remote_session_open_library(self.handle.raw, &mut raw)
        })?;
        unsafe { Library::adopt(raw) }
    }
    /// Observe this connection, even when another library is selected. The
    /// initial and later states arrive on dispatch and may be coalesced.
    pub fn register_listener(
        &self,
        context: &Context,
        callback: impl Fn(RemoteState) + 'static,
    ) -> Result<RemoteSubscription> {
        let observer = Rc::new(Observer {
            callback: Box::new(callback),
            panics: context.state.panics.clone(),
        });
        let mut registration = Registration::default();
        check("observe remote", unsafe {
            ffi::mc_remote_session_register_listener(
                context.as_raw(),
                self.handle.raw,
                Some(changed),
                Rc::as_ptr(&observer).cast_mut().cast(),
                &mut registration.0,
            )
        })?;
        Ok(RemoteSubscription {
            _registration: registration,
            _observer: observer,
        })
    }

    /// Access the native session without transferring ownership.
    pub fn as_raw(&self) -> *mut ffi::mc_remote_session {
        self.handle.as_raw()
    }
}
impl Drop for RemoteSession {
    fn drop(&mut self) {
        unsafe {
            ffi::mc_remote_session_destroy(&mut self.handle.raw);
        }
    }
}

/// Drop this subscription to stop receiving remote state changes.
pub struct RemoteSubscription {
    _registration: Registration,
    _observer: Rc<Observer>,
}
