use crate::ffi;
use std::fmt;

/// Native failure categories. Unknown codes remain intact for newer SDKs.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum ErrorKind {
    /// An input was invalid; no operation was accepted.
    InvalidArgument,
    /// The requested resource does not exist or is no longer available.
    NotFound,
    /// The backend or installed providers do not support this operation.
    Unsupported,
    /// The operation cannot run in the current state.
    Busy,
    /// The request completed with cancellation.
    Cancelled,
    /// A filesystem or network operation failed.
    Io,
    /// A provider reported a failure.
    Plugin,
    /// An unexpected native failure occurred.
    Internal,
    /// The supplied storage was too small.
    BufferTooSmall,
    /// The native request queue is full.
    QueueFull,
    /// The queue changed since the supplied snapshot was captured.
    StaleSnapshot,
    /// A mutation has already reached its backend and still completes.
    InFlight,
    /// A remote write may have applied; reread before retrying it.
    OutcomeUnknown,
    /// The operation was called outside its owner thread.
    WrongThread,
    /// The remote request exceeds the server limit.
    RequestTooLarge,
    /// This edit would mix tracks from different libraries in the play queue.
    LibraryMismatch,
    /// The Rust owner has stopped or closed its native runtime.
    Closed,
    /// Native text or an input path could not be represented as UTF-8.
    InvalidUtf8,
    /// The native response did not satisfy its documented shape.
    InvalidResponse,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(i32),
}

impl ErrorKind {
    pub(crate) fn from_raw(code: i32) -> Self {
        match code {
            ffi::MC_ERROR_INVALID_ARGUMENT => ErrorKind::InvalidArgument,
            ffi::MC_ERROR_NOT_FOUND => ErrorKind::NotFound,
            ffi::MC_ERROR_UNSUPPORTED => ErrorKind::Unsupported,
            ffi::MC_ERROR_BUSY => ErrorKind::Busy,
            ffi::MC_ERROR_CANCELLED => ErrorKind::Cancelled,
            ffi::MC_ERROR_IO => ErrorKind::Io,
            ffi::MC_ERROR_PLUGIN => ErrorKind::Plugin,
            ffi::MC_ERROR_INTERNAL => ErrorKind::Internal,
            ffi::MC_ERROR_BUFFER_TOO_SMALL => ErrorKind::BufferTooSmall,
            ffi::MC_ERROR_QUEUE_FULL => ErrorKind::QueueFull,
            ffi::MC_ERROR_STALE_SNAPSHOT => ErrorKind::StaleSnapshot,
            ffi::MC_ERROR_IN_FLIGHT => ErrorKind::InFlight,
            ffi::MC_ERROR_OUTCOME_UNKNOWN => ErrorKind::OutcomeUnknown,
            ffi::MC_ERROR_REQUEST_TOO_LARGE => ErrorKind::RequestTooLarge,
            ffi::MC_ERROR_LIBRARY_MISMATCH => ErrorKind::LibraryMismatch,
            ffi::MC_ERROR_WRONG_THREAD => ErrorKind::WrongThread,
            _ => ErrorKind::Unknown(code),
        }
    }
}

/// An owned diagnostic; it remains valid after the native completion returns.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct Error {
    /// The category of this result.
    pub kind: ErrorKind,
    /// The operation that failed.
    pub operation: &'static str,
    /// An owned diagnostic from the native API, or an explanation from this binding.
    pub message: String,
    /// Original C status code; None for errors detected by Rust.
    pub native_code: Option<i32>,
}

/// The result of a musikcore operation, with an owned typed error on failure.
pub type Result<T> = std::result::Result<T, Error>;

impl Error {
    pub(crate) fn binding(
        kind: ErrorKind,
        operation: &'static str,
        message: impl Into<String>,
    ) -> Self {
        Self {
            kind,
            operation,
            message: message.into(),
            native_code: None,
        }
    }

    pub(crate) unsafe fn native(
        operation: &'static str,
        code: i32,
        error: *const ffi::mc_error,
    ) -> Self {
        let view = unsafe { ffi::mc_error_get_message(error) };
        let message = if view.data.is_null() {
            String::new()
        } else {
            String::from_utf8_lossy(unsafe {
                std::slice::from_raw_parts(view.data.cast(), view.length)
            })
            .into_owned()
        };
        Self {
            kind: ErrorKind::from_raw(code),
            operation,
            message,
            native_code: Some(code),
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        if self.message.is_empty() {
            write!(f, "{}: {:?}", self.operation, self.kind)
        } else {
            write!(f, "{}: {}", self.operation, self.message)
        }
    }
}

impl std::error::Error for Error {}

pub(crate) fn check(operation: &'static str, code: i32) -> Result<()> {
    if code == 0 {
        Ok(())
    } else {
        Err(unsafe { Error::native(operation, code, std::ptr::null()) })
    }
}

pub(crate) fn c_string(value: &str) -> Result<std::ffi::CString> {
    std::ffi::CString::new(value).map_err(|_| {
        Error::binding(ErrorKind::InvalidArgument, "encode text", "text contains an embedded NUL")
    })
}

pub(crate) fn text(value: &str) -> Result<ffi::mc_string_view> {
    if value.contains('\0') {
        return Err(Error::binding(
            ErrorKind::InvalidArgument,
            "encode text",
            "embedded NUL is not supported",
        ));
    }
    Ok(crate::view(value))
}

/* callers establish the storage lifetime from the enclosing native owner or
callback. UTF-8 is checked rather than trusted when crossing the C boundary. */
pub(crate) unsafe fn string<'a>(view: ffi::mc_string_view) -> Result<Option<&'a str>> {
    if view.data.is_null() {
        return Ok(None);
    }
    std::str::from_utf8(unsafe { std::slice::from_raw_parts(view.data.cast(), view.length) })
        .map(Some)
        .map_err(|e| Error::binding(ErrorKind::InvalidUtf8, "read text", e.to_string()))
}

pub(crate) unsafe fn copy_c_string(value: *const std::ffi::c_char) -> Result<String> {
    if value.is_null() {
        return Err(Error::binding(ErrorKind::InvalidResponse, "read text", "missing string"));
    }
    unsafe { std::ffi::CStr::from_ptr(value) }
        .to_str()
        .map(str::to_owned)
        .map_err(|error| Error::binding(ErrorKind::InvalidUtf8, "read text", error.to_string()))
}

pub(crate) unsafe fn owned(view: ffi::mc_string_view) -> Result<String> {
    Ok(unsafe { string(view)? }.unwrap_or_default().to_owned())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn native_categories_preserve_unknown_codes_and_do_not_require_details() {
        /* status is authoritative even when allocation failure prevents core
        from supplying a diagnostic. preserve new codes instead of masking them. */
        let expected = [
            ErrorKind::InvalidArgument,
            ErrorKind::NotFound,
            ErrorKind::Unsupported,
            ErrorKind::Busy,
            ErrorKind::Cancelled,
            ErrorKind::Io,
            ErrorKind::Plugin,
            ErrorKind::Internal,
            ErrorKind::BufferTooSmall,
            ErrorKind::QueueFull,
            ErrorKind::StaleSnapshot,
            ErrorKind::InFlight,
            ErrorKind::OutcomeUnknown,
            ErrorKind::WrongThread,
            ErrorKind::RequestTooLarge,
            ErrorKind::LibraryMismatch,
        ];
        for (index, kind) in expected.into_iter().enumerate() {
            let error = unsafe { Error::native("operation", index as i32 + 1, std::ptr::null()) };
            assert_eq!(error.kind, kind);
            assert_eq!(error.native_code, Some(index as i32 + 1));
            assert!(!error.to_string().is_empty());
        }
        assert_eq!(
            unsafe { Error::native("future", -42, std::ptr::null()) }.kind,
            ErrorKind::Unknown(-42)
        );
    }

    #[test]
    fn native_text_checks_encoding_without_losing_missing_or_empty() {
        /* C views distinguish absent storage from explicit empty text. neither
        case may cause a null slice, and invalid bytes must not become a Rust str. */
        assert_eq!(unsafe { string(ffi::mc_string_view::default()) }.unwrap(), None);
        assert_eq!(unsafe { string(crate::view("")) }.unwrap(), Some(""));
        let invalid = [0xffu8];
        let view = ffi::mc_string_view {
            data: invalid.as_ptr().cast(),
            length: 1,
        };
        assert_eq!(unsafe { string(view) }.unwrap_err().kind, ErrorKind::InvalidUtf8);
    }
}
