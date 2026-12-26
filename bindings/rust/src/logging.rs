use crate::{
    Context, Result,
    error::{check, owned},
    ffi,
};
use std::{cell::RefCell, ffi::c_void};
/// Severity of a runtime diagnostic.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum LogLevel {
    /// Detailed diagnostic output.
    Verbose,
    /// Informational output.
    Info,
    /// A recoverable problem or unexpected condition.
    Warning,
    /// A failure diagnostic.
    Error,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

impl LogLevel {
    fn raw(self) -> u32 {
        match self {
            Self::Verbose => ffi::MC_LOG_VERBOSE,
            Self::Info => ffi::MC_LOG_INFO,
            Self::Warning => ffi::MC_LOG_WARNING,
            Self::Error => ffi::MC_LOG_ERROR,
            Self::Unknown(value) => value,
        }
    }
    fn from_raw(value: u32) -> Self {
        match value {
            ffi::MC_LOG_VERBOSE => Self::Verbose,
            ffi::MC_LOG_INFO => Self::Info,
            ffi::MC_LOG_WARNING => Self::Warning,
            ffi::MC_LOG_ERROR => Self::Error,
            other => Self::Unknown(other),
        }
    }
}

/// A copied runtime diagnostic. It remains valid after dispatch returns.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct LogEntry {
    /// Diagnostic severity.
    pub level: LogLevel,
    /// Subsystem or component that produced the diagnostic.
    pub tag: String,
    /// An owned diagnostic from the native API, or an explanation from this binding.
    pub message: String,
}
pub(crate) unsafe extern "C" fn receive(
    data: *mut c_void,
    level: u32,
    tag: ffi::mc_string_view,
    message: ffi::mc_string_view,
) {
    let logs = unsafe { &*data.cast::<RefCell<Vec<LogEntry>>>() };
    let entry = LogEntry {
        level: LogLevel::from_raw(level),
        tag: unsafe { owned(tag) }.unwrap_or_else(|e| e.to_string()),
        message: unsafe { owned(message) }.unwrap_or_else(|e| e.to_string()),
    };
    logs.borrow_mut().push(entry);
}

impl Context {
    /// Queue a diagnostic. Enable logging on ContextBuilder to collect it via
    /// take_logs after dispatch; this does not run a user callback inline.
    pub fn log(&self, level: LogLevel, tag: &str, message: &str) -> Result<()> {
        self.ensure_running()?;

        let tag = crate::error::c_string(tag)?;

        let message = crate::error::c_string(message)?;
        check("write log", unsafe {
            ffi::mc_log_write(level.raw(), tag.as_ptr(), message.as_ptr())
        })
    }
    /// Take diagnostics delivered during dispatch. This is empty if logging
    /// was not enabled when the Context was created.
    pub fn take_logs(&self) -> Vec<LogEntry> {
        self.logs.take()
    }
}
