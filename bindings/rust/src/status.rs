use crate::{
    Context, Library, Result,
    error::{check, copy_c_string},
    ffi,
};
use std::{ffi::c_void, ptr};
/// Selected library type, including an empty selection.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum SelectedLibrary {
    /// No selection or failure is present.
    None,
    /// The host's local library or local scan paths.
    Local,
    /// A remote server library.
    Remote,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

/// Connectivity of the selected library.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum LibraryConnection {
    /// No connection is active.
    Disconnected,
    /// A connection attempt is in progress.
    Connecting,
    /// The server connection is usable.
    Connected,
    /// The server rejected authentication.
    AuthenticationFailed,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

/// Reason for the last selected remote library connection failure.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum LibraryConnectionError {
    /// No selection or failure is present.
    None,
    /// The operation or connection failed.
    Failed,
    /// The remote connection closed.
    Closed,
    /// The server rejected the password.
    InvalidPassword,
    /// The server major/minor version is incompatible with this client.
    IncompatibleVersion,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

/// Operations supported by a library, independent of the current connection.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct LibraryCapabilities(u32);

impl LibraryCapabilities {
    /// Read tracks and metadata.
    pub const READ: Self = Self(ffi::MC_LIBRARY_CAPABILITY_READ);
    /// Submit rating and playlist edits.
    pub const WRITE: Self = Self(ffi::MC_LIBRARY_CAPABILITY_WRITE);
    /// Start local scans through the owning context.
    pub const INDEX: Self = Self(ffi::MC_LIBRARY_CAPABILITY_INDEX);
    /// Observe changes to this library’s playlists.
    pub const PLAYLIST_EVENTS: Self = Self(ffi::MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS);
    /// Discover and evaluate predicates in the current browsing scope.
    pub const TRACK_PREDICATES: Self = Self(ffi::MC_LIBRARY_CAPABILITY_TRACK_PREDICATES);
    /// Can evaluate saved predicates. Editing also requires WRITE.
    pub const SMART_PLAYLISTS: Self = Self(ffi::MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS);

    /// Whether the library supports all of the requested operations.
    pub fn contains(self, other: Self) -> bool {
        self.0 & other.0 == other.0
    }
}
impl std::ops::BitOr for LibraryCapabilities {
    type Output = Self;
    fn bitor(self, rhs: Self) -> Self {
        Self(self.0 | rhs.0)
    }
}

/// An owned status snapshot. Endpoint and server_version remain valid after
/// this call and can be shown when a server rejects the client's version.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct LibraryStatus {
    /// The category of this result.
    pub kind: SelectedLibrary,
    /// Library connectivity.
    pub connection: LibraryConnection,
    /// Last remote connection failure, if any.
    pub error: LibraryConnectionError,
    /// True for an open view. For a host-configured selection, indicates
    /// whether local scan paths or remote settings are present.
    pub configured: bool,
    /// Supported operations. Check connectivity separately.
    pub capabilities: LibraryCapabilities,
    /// Remote endpoint; empty for local libraries.
    pub endpoint: String,
    /// Version reported by the remote server, when available.
    pub server_version: String,
    /// Persistent database UUID, if available. Use `same_library` to check live IDs.
    pub uuid: Option<String>,
}

unsafe extern "C" fn read(data: *mut c_void, value: *const ffi::mc_library_status) {
    let value = unsafe { &*value };
    let result = (|| unsafe {
        Ok(LibraryStatus {
            kind: match value.kind {
                ffi::MC_LIBRARY_LOCAL => SelectedLibrary::Local,
                ffi::MC_LIBRARY_REMOTE => SelectedLibrary::Remote,
                ffi::MC_LIBRARY_NONE => SelectedLibrary::None,
                v => SelectedLibrary::Unknown(v),
            },
            connection: match value.state {
                ffi::MC_LIBRARY_DISCONNECTED => LibraryConnection::Disconnected,
                ffi::MC_LIBRARY_CONNECTING => LibraryConnection::Connecting,
                ffi::MC_LIBRARY_CONNECTED => LibraryConnection::Connected,
                ffi::MC_LIBRARY_AUTHENTICATION_FAILED => LibraryConnection::AuthenticationFailed,
                v => LibraryConnection::Unknown(v),
            },
            error: match value.error {
                ffi::MC_LIBRARY_CONNECTION_OK => LibraryConnectionError::None,
                ffi::MC_LIBRARY_CONNECTION_FAILED => LibraryConnectionError::Failed,
                ffi::MC_LIBRARY_CONNECTION_CLOSED => LibraryConnectionError::Closed,
                ffi::MC_LIBRARY_CONNECTION_INVALID_PASSWORD => {
                    LibraryConnectionError::InvalidPassword
                }
                ffi::MC_LIBRARY_CONNECTION_INCOMPATIBLE_VERSION => {
                    LibraryConnectionError::IncompatibleVersion
                }
                v => LibraryConnectionError::Unknown(v),
            },
            configured: value.configured,
            capabilities: LibraryCapabilities(value.capabilities),
            endpoint: copy_c_string(value.endpoint)?,
            server_version: copy_c_string(value.server_version)?,
            uuid: match copy_c_string(value.uuid)? {
                uuid if uuid.is_empty() => None,
                uuid => Some(uuid),
            },
        })
    })();
    unsafe {
        *data.cast::<Result<Option<LibraryStatus>>>() = result.map(Some);
    }
}

impl Context {
    /// Read the selected library's connection details without starting a
    /// connection or changing the selection. Strings are copied into the result.
    pub fn library_status(&self) -> Result<LibraryStatus> {
        self.ensure_running()?;

        read_status(|data| unsafe {
            ffi::mc_context_read_library_status(self.as_raw(), Some(read), data)
        })
    }
}

impl Library {
    /// Read this view’s status without selecting it.
    pub fn status(&self) -> Result<LibraryStatus> {
        read_status(|data| unsafe { ffi::mc_library_read_status(self.as_raw(), Some(read), data) })
    }
}

fn read_status(call: impl FnOnce(*mut c_void) -> i32) -> Result<LibraryStatus> {
    let mut out: Result<Option<LibraryStatus>> = Ok(None);
    check("read library status", call(ptr::from_mut(&mut out).cast()))?;
    out?.ok_or_else(|| {
        crate::Error::binding(
            crate::ErrorKind::InvalidResponse,
            "read library status",
            "missing inline result",
        )
    })
}
