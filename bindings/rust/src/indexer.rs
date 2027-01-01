use crate::context::{Pending, State, live};
use crate::subscriptions::Registration;
use crate::{
    Context, ErrorKind, Library, Request, Result,
    error::{c_string, check},
    ffi,
    library::{slice, status},
};
use std::{
    cell::RefCell,
    ffi::c_void,
    ptr,
    rc::{Rc, Weak},
};

/// How to scan this local library.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum Scan {
    /// All configured scan sources.
    All,
    /// Reread track metadata and rescan every source.
    Rebuild,
}

impl Scan {
    fn raw(self) -> u32 {
        match self {
            Self::All => ffi::MC_INDEXER_SCAN_ALL,
            Self::Rebuild => ffi::MC_INDEXER_REBUILD,
        }
    }
}

/// Current local indexer state, independent of the selected library.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum IndexerState {
    /// No scan is running.
    Idle,
    /// A scan is running.
    Indexing,
    /// Cancellation or shutdown is in progress.
    Stopping,
    /// The transport or service is stopped.
    Stopped,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

/// A scan notification. Progress notifications can be coalesced before dispatch.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum IndexerEvent {
    /// A scan started; carries its processed item count.
    Started(i32),
    /// Scan progress; carries its processed item count.
    Progress(i32),
    /// A scan finished; carries the number of processed items.
    Finished(i32),
    /// A scan was cancelled; carries the number of processed items.
    Cancelled(i32),
    /// A scan failed. Earlier batches may already have been saved.
    Failed(ErrorKind),
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32, i32),
}

unsafe extern "C" fn event(data: *mut c_void, raw: *const ffi::mc_indexer_event) {
    let kind = unsafe { (*raw).type_ };
    /* an unknown event may have a different payload. */
    let updates = || unsafe { (*raw).payload.updates };
    let value = match kind {
        ffi::MC_INDEXER_STARTED => IndexerEvent::Started(updates()),
        ffi::MC_INDEXER_PROGRESS => IndexerEvent::Progress(updates()),
        ffi::MC_INDEXER_FINISHED => IndexerEvent::Finished(updates()),
        ffi::MC_INDEXER_CANCELLED => IndexerEvent::Cancelled(updates()),
        ffi::MC_INDEXER_FAILED => {
            IndexerEvent::Failed(ErrorKind::from_raw(unsafe { (*raw).payload.result }))
        }
        other => IndexerEvent::Unknown(other, 0),
    };
    unsafe { &*data.cast::<RefCell<Vec<IndexerEvent>>>() }.borrow_mut().push(value);
}

unsafe extern "C" fn scan_done(code: i32, error: *const ffi::mc_error, data: *mut c_void) {
    unsafe {
        Pending::finish(data, || status(code, error, "schedule scan", || Ok(())));
    }
}

unsafe extern "C" fn paths(
    data: *mut c_void,
    values: *const *const std::ffi::c_char,
    count: usize,
) {
    let result = unsafe { slice(values, count) }.and_then(|values| {
        values.iter().map(|value| unsafe { crate::error::copy_c_string(*value) }).collect()
    });
    unsafe {
        *data.cast::<Result<Vec<String>>>() = result;
    }
}

/// Access the local indexer on its context thread. Not Clone or Copy. Dropping
/// this view removes its event subscription; it does not cancel a scan.
/// Events arrive during Context::dispatch and are drained with take_events.
/// It may outlive the context; subsequent operations then return Closed.
pub struct Indexer {
    context: Weak<State>,
    library: Library,
    subscription: Registration,
    events: Box<RefCell<Vec<IndexerEvent>>>,
}

impl Library {
    /// Observe and control this writable library's indexer on its owning context.
    /// Requires `Services::INDEXER`. Each view receives its own scan events.
    pub fn indexer(&self, context: &Context) -> Result<Indexer> {
        context.ensure_running()?;

        let mut indexer = Indexer {
            context: Rc::downgrade(&context.state),
            library: self.retain(),
            events: Box::new(RefCell::new(Vec::new())),
            subscription: Registration::default(),
        };
        check("observe indexer", unsafe {
            ffi::mc_library_indexer_register_listener(
                context.as_raw(),
                self.as_raw(),
                Some(event),
                ptr::from_mut(indexer.events.as_mut()).cast(),
                &mut indexer.subscription.0,
            )
        })?;
        Ok(indexer)
    }
}

impl Indexer {
    /// Read scan state. A delivered terminal event may describe an earlier scan.
    pub fn state(&self) -> Result<IndexerState> {
        let mut value = 0;
        check("read indexer", unsafe {
            ffi::mc_library_indexer_get_state(
                live(&self.context)?.handle.get(),
                self.library.as_raw(),
                &mut value,
            )
        })?;
        Ok(match value {
            ffi::MC_INDEXER_IDLE => IndexerState::Idle,
            ffi::MC_INDEXER_INDEXING => IndexerState::Indexing,
            ffi::MC_INDEXER_STOPPING => IndexerState::Stopping,
            ffi::MC_INDEXER_STOPPED => IndexerState::Stopped,
            other => IndexerState::Unknown(other),
        })
    }
    /// Copy the configured scan paths. Remote selection does not change them.
    pub fn paths(&self) -> Result<Vec<String>> {
        let mut result = Ok(Vec::new());
        check("read index paths", unsafe {
            ffi::mc_library_indexer_read_paths(
                live(&self.context)?.handle.get(),
                self.library.as_raw(),
                Some(paths),
                ptr::from_mut(&mut result).cast(),
            )
        })?;
        result
    }
    /// Add a directory and queue a scan if the set changes.
    pub fn add_path(&mut self, path: &str) -> Result<()> {
        let path = c_string(path)?;
        check("add index path", unsafe {
            ffi::mc_library_indexer_add_path(
                live(&self.context)?.handle.get(),
                self.library.as_raw(),
                path.as_ptr(),
            )
        })
    }
    /// Remove a directory and queue a scan if the set changes.
    pub fn remove_path(&mut self, path: &str) -> Result<()> {
        let path = c_string(path)?;
        check("remove index path", unsafe {
            ffi::mc_library_indexer_remove_path(
                live(&self.context)?.handle.get(),
                self.library.as_raw(),
                path.as_ptr(),
            )
        })
    }
    /// Replace the directories and queue one scan if the set changes.
    /// An empty slice clears the paths.
    pub fn set_paths(&mut self, paths: &[String]) -> Result<()> {
        let paths = paths.iter().map(|path| c_string(path)).collect::<Result<Vec<_>>>()?;
        let entries: Vec<_> = paths.iter().map(|path| path.as_ptr()).collect();
        check("set index paths", unsafe {
            ffi::mc_library_indexer_set_paths(
                live(&self.context)?.handle.get(),
                self.library.as_raw(),
                entries.as_ptr(),
                entries.len(),
            )
        })
    }

    /// Queue a scan without requesting a result.
    pub fn schedule(&mut self, scan: Scan) -> Result<()> {
        check("schedule scan", unsafe {
            ffi::mc_library_indexer_schedule(
                live(&self.context)?.handle.get(),
                self.library.as_raw(),
                scan.raw(),
                None,
                ptr::null_mut(),
                ptr::null_mut(),
            )
        })
    }

    /// Queue a scan and receive this request's outcome once during dispatch
    /// or shutdown, even if another request shares the same scan.
    pub fn schedule_with_completion(
        &mut self,
        scan: Scan,
        done: impl FnOnce(Result<()>) + 'static,
    ) -> Result<Request> {
        let state = live(&self.context)?;
        Pending::submit(&state, "schedule scan", done, |data, id| unsafe {
            ffi::mc_library_indexer_schedule(
                state.handle.get(),
                self.library.as_raw(),
                scan.raw(),
                Some(scan_done),
                data,
                id,
            )
        })
    }

    /// Cooperatively stop the current scan and discard already queued scans.
    /// Committed metadata stays saved; a later scan can still be scheduled.
    pub fn cancel(&mut self) -> Result<()> {
        check("cancel scan", unsafe {
            ffi::mc_library_indexer_cancel(live(&self.context)?.handle.get(), self.library.as_raw())
        })
    }
    /// Take notifications delivered since the last call.
    pub fn take_events(&self) -> Vec<IndexerEvent> {
        self.events.take()
    }
}
