use crate::{Error, ErrorKind, Result, error::check, ffi};
use std::{
    any::Any,
    cell::{Cell, RefCell},
    ffi::c_void,
    panic::{self, AssertUnwindSafe},
    path::Path,
    ptr,
    rc::{Rc, Weak},
    sync::{Arc, Mutex},
};

/// Services are fixed at context creation; native code expands prerequisites.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Services(pub(crate) u32);
impl Services {
    /// Request processing only; no managed engine services.
    pub const NONE: Self = Self(ffi::MC_SERVICE_NONE);
    /// Local library services.
    pub const LIBRARY: Self = Self(ffi::MC_SERVICE_LIBRARY);
    /// Provider discovery and URI playback prerequisites.
    pub const PLUGINS: Self = Self(ffi::MC_SERVICE_PLUGINS);
    /// Local indexing, with library and provider prerequisites.
    pub const INDEXER: Self = Self(ffi::MC_SERVICE_INDEXER);
    /// Library playback, with library and provider prerequisites.
    pub const PLAYBACK: Self = Self(ffi::MC_SERVICE_PLAYBACK);
    /// All engine services; the default.
    pub const ALL: Self = Self(ffi::MC_SERVICE_ALL);
    /// Whether this set includes every requested service bit.
    pub fn contains(self, other: Self) -> bool {
        self.0 & other.0 == other.0
    }
}

impl std::ops::BitOr for Services {
    type Output = Self;
    fn bitor(self, rhs: Self) -> Self {
        Self(self.0 | rhs.0)
    }
}

type Panic = Box<dyn Any + Send>;
#[derive(Clone, Default)]
pub(crate) struct Panics(Arc<Mutex<Option<Panic>>>);
impl Panics {
    /* postpone unwinding until Rust regains control from the native stack. */
    pub(crate) fn run(&self, call: impl FnOnce()) {
        if let Err(payload) = panic::catch_unwind(AssertUnwindSafe(call)) {
            let mut pending = self.0.lock().unwrap_or_else(|e| e.into_inner());
            if pending.is_none() {
                *pending = Some(payload);
            }
        }
    }
    pub(crate) fn resume(&self) {
        let pending = self.0.lock().unwrap_or_else(|e| e.into_inner()).take();
        if let Some(payload) = pending {
            panic::resume_unwind(payload);
        }
    }
}

struct Signal {
    wake: crate::Wake,
    panics: Panics,
}

thread_local! {
    /* callbacks may signal from any native thread. only the publishing thread
    must reject reentrant dispatch/teardown; other threads can quiesce normally. */
    static WAKE_DEPTH: Cell<usize> = const { Cell::new(0) };
}

fn wake_active() -> bool {
    WAKE_DEPTH.with(|depth| depth.get() != 0)
}

fn dispatch_boundary(operation: &'static str) -> Result<()> {
    if wake_active() {
        return Err(Error::binding(
            ErrorKind::Busy,
            operation,
            "wakeup hooks may only signal the host loop",
        ));
    }
    Ok(())
}

unsafe extern "C" fn wake(data: *mut c_void) {
    let signal = unsafe { &*data.cast::<Signal>() };
    WAKE_DEPTH.with(|depth| {
        let previous = depth.replace(depth.get() + 1);
        signal.panics.run(|| match &signal.wake {
            crate::Wake::Callback(callback) => callback(),
            crate::Wake::Thread(thread) => thread.unpark(),
        });
        depth.set(previous);
    });
}

pub(crate) struct State {
    pub(crate) handle: Cell<*mut ffi::mc_context>,
    pub(crate) panics: Panics,
    pub(crate) running: Cell<bool>,
    dispatching: Cell<bool>,
}

/* keep reentrant teardown from retiring live registrations. reset before
resuming a user panic so a caught callback panic leaves the runtime usable. */
struct DispatchGuard<'a>(&'a Cell<bool>);
impl<'a> DispatchGuard<'a> {
    fn enter(active: &'a Cell<bool>) -> Result<Self> {
        if active.replace(true) {
            return Err(Error::binding(
                ErrorKind::Busy,
                "enter dispatcher",
                "dispatch or shutdown is already active",
            ));
        }
        Ok(Self(active))
    }
}
impl Drop for DispatchGuard<'_> {
    fn drop(&mut self) {
        self.0.set(false);
    }
}

/* views do not retain the runtime. shutdown retires their native callbacks
before owner storage can disappear; later calls report Closed. */
pub(crate) fn live(state: &Weak<State>) -> Result<Rc<State>> {
    state.upgrade().filter(|state| state.running.get() && !state.handle.get().is_null()).ok_or_else(
        || Error::binding(ErrorKind::Closed, "access runtime", "context is stopped or closed"),
    )
}

/// Owns one native runtime on its creating thread. Not Clone, Copy, Send, or Sync.
/// Drop settles accepted requests before releasing callback storage. Dispatch is
/// explicit, so callers can integrate with any event loop without an executor.
/// Callback panics unwind only after C returns. Drop also propagates a queued
/// panic unless Rust is already unwinding, avoiding a second panic in cleanup.
///
/// ```compile_fail
/// # fn example(context: musikcore::Context) {
/// std::thread::spawn(move || context.dispatch());
/// # }
/// ```
pub struct Context {
    pub(crate) state: Rc<State>,
    _signal: Box<Signal>,
    pub(crate) logs: Box<RefCell<Vec<crate::LogEntry>>>,
}

/// Per-context metadata query budgets. Zero selects the native default for
/// that field. Values must fit a signed 32-bit C option. A default row count
/// above max_rows is capped by the native engine.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct QueryLimits {
    /// Rows returned when a query uses limit zero.
    pub default_rows: usize,
    /// Largest accepted row limit for one metadata request.
    pub max_rows: usize,
    /// Largest accepted metadata key count for one request.
    pub max_fields: usize,
}

impl Default for QueryLimits {
    fn default() -> Self {
        Self {
            default_rows: ffi::MC_TRACK_QUERY_DEFAULT_LIMIT as usize,
            max_rows: ffi::MC_TRACK_QUERY_MAX_LIMIT as usize,
            max_fields: ffi::MC_TRACK_QUERY_MAX_FIELDS as usize,
        }
    }
}

/// Configures a runtime without exposing C struct sizes or pointer lifetimes.
/// All services are enabled by default. Use `Services::NONE` for externally
/// owned libraries and remote sessions; this never starts a local library.
pub struct ContextBuilder<'a> {
    services: Services,
    plugins: Option<&'a Path>,
    start_local: bool,
    logging: bool,
    wake: Option<crate::Wake>,
    limits: QueryLimits,
}

impl Default for ContextBuilder<'_> {
    fn default() -> Self {
        Self {
            services: Services::ALL,
            plugins: None,
            start_local: false,
            logging: false,
            wake: None,
            limits: QueryLimits::default(),
        }
    }
}

impl<'a> ContextBuilder<'a> {
    /// Set metadata page and projection limits before creating the runtime.
    pub fn query_limits(mut self, limits: QueryLimits) -> Self {
        self.limits = limits;
        self
    }

    /// Enable runtime diagnostics collected by Context::take_logs after dispatch.
    pub fn logging(mut self, enabled: bool) -> Self {
        self.logging = enabled;
        self
    }

    /// Choose services once at creation; prerequisites are added automatically.
    pub fn services(mut self, services: Services) -> Self {
        self.services = services;
        self
    }
    /// Choose the provider directory before native plugin discovery.
    pub fn plugin_directory(mut self, directory: &'a Path) -> Self {
        self.plugins = Some(directory);
        self
    }
    /// Start with the local library without connecting the saved remote.
    pub fn start_local(mut self, enabled: bool) -> Self {
        self.start_local = enabled;
        self
    }
    /// Choose how native workers signal your host event loop.
    pub fn wake(mut self, wake: crate::Wake) -> Self {
        self.wake = Some(wake);
        self
    }
    /// Create the runtime on this thread. Multiple Services::NONE contexts may share the process with one default engine.
    pub fn build(self) -> Result<Context> {
        let panics = Panics::default();
        let mut signal = Box::new(Signal {
            wake: self.wake.unwrap_or_else(|| crate::Wake::Thread(std::thread::current())),
            panics: panics.clone(),
        });
        let mut logs = Box::new(RefCell::new(Vec::new()));
        let plugins = self
            .plugins
            .map(|p| {
                p.to_str().ok_or_else(|| {
                    Error::binding(
                        ErrorKind::InvalidUtf8,
                        "create context",
                        "plugin path must be UTF-8",
                    )
                })
            })
            .transpose()?;

        let flags = if self.start_local {
            ffi::MC_CONTEXT_START_LOCAL
        } else {
            0
        } | if self.logging {
            ffi::MC_CONTEXT_ENABLE_LOGGING
        } else {
            0
        };
        let option = |value: usize| {
            i32::try_from(value).map_err(|_| {
                Error::binding(
                    ErrorKind::InvalidArgument,
                    "create context",
                    "query limits must fit a signed 32-bit value",
                )
            })
        };
        let plugins = crate::error::c_string(plugins.unwrap_or_default())?;
        let options = ffi::mc_context_options {
            struct_size: size_of::<ffi::mc_context_options>() as u32,
            services: self.services.0,
            requested_abi_version: crate::ABI_VERSION,
            plugin_directory: plugins.as_ptr(),
            flags,
            track_query_default_limit: option(self.limits.default_rows)?,
            track_query_max_limit: option(self.limits.max_rows)?,
            track_query_max_fields: option(self.limits.max_fields)?,
            log: if self.logging {
                Some(crate::logging::receive)
            } else {
                None
            },
            log_user_data: ptr::from_mut(logs.as_mut()).cast(),
            wakeup: Some(wake),
            wakeup_user_data: ptr::from_mut(signal.as_mut()).cast(),
        };
        let mut handle = ptr::null_mut();
        let mut error = ptr::null_mut();
        let code = unsafe { ffi::mc_context_create(&options, &mut handle, &mut error) };
        let result = if code == 0 {
            Ok(())
        } else {
            Err(unsafe { Error::native("create context", code, error) })
        };
        unsafe { ffi::mc_error_destroy(&mut error) };
        result?;
        // A context without services needs its dispatcher before observers can register.
        if self.services.0 == ffi::MC_SERVICE_NONE
            && let Err(error) =
                check("bind context dispatcher", unsafe { ffi::mc_context_bind_dispatcher(handle) })
        {
            unsafe { ffi::mc_context_destroy(&mut handle) };
            return Err(error);
        }
        Ok(Context {
            state: Rc::new(State {
                handle: Cell::new(handle),
                panics,
                running: Cell::new(true),
                dispatching: Cell::new(false),
            }),
            _signal: signal,
            logs,
        })
    }
}

impl Context {
    /// Configure a runtime. Defaults enable all engine services.
    pub fn builder<'a>() -> ContextBuilder<'a> {
        ContextBuilder::default()
    }
    /// Raw interoperability escape hatch. Dereferencing or retaining this
    /// pointer remains the caller's responsibility; Context owns its lifetime.
    pub fn as_raw(&self) -> *mut ffi::mc_context {
        self.state.handle.get()
    }
    /// Read the fixed service set, including automatically added prerequisites.
    pub fn services(&self) -> Result<Services> {
        let mut services = 0;
        check("read services", unsafe {
            ffi::mc_context_get_services(self.as_raw(), &mut services)
        })?;
        Ok(Services(services))
    }
    /// Runs ready callbacks on this thread. A panicking Rust callback resumes
    /// unwinding here only after its native call stack has returned.
    pub fn dispatch(&self) -> Result<()> {
        self.drive("dispatch", |handle| unsafe { ffi::mc_context_dispatch(handle) })
    }

    /// Block until work arrives and run one dispatch pass on this thread.
    /// A pass can deliver several callbacks or none. Check your exit condition
    /// after each pass. Never wait inside a callback or while holding a lock it needs.
    pub fn wait_and_dispatch(&self) -> Result<()> {
        self.drive("wait and dispatch", |handle| unsafe {
            ffi::mc_context_wait_and_dispatch(handle)
        })
    }

    /// Dispatch until this context has delivered the request's callback.
    /// Other callbacks may run. Waiting again returns immediately. Success
    /// means delivery finished, even if the callback received an error or
    /// cancellation. A failed wait leaves the request scheduled.
    pub fn wait(&self, request: &Request) -> Result<()> {
        if !request.state.ptr_eq(&Rc::downgrade(&self.state)) {
            return Err(Error::binding(
                ErrorKind::InvalidArgument,
                "wait for request",
                "request belongs to another context",
            ));
        }
        self.drive("wait for request", |handle| unsafe { ffi::mc_request_wait(handle, request.id) })
    }

    fn drive(
        &self,
        operation: &'static str,
        run: impl FnOnce(*mut ffi::mc_context) -> i32,
    ) -> Result<()> {
        dispatch_boundary(operation)?;
        self.ensure_running()?;
        let dispatch = DispatchGuard::enter(&self.state.dispatching)?;
        let result = check(operation, run(self.as_raw()));
        drop(dispatch);
        self.state.panics.resume();
        result
    }

    /// Stop services and settle accepted requests. Owned result pages remain readable.
    pub fn shutdown(&mut self) -> Result<()> {
        dispatch_boundary("shutdown")?;
        let dispatch = self.prepare_shutdown()?;
        let result = check("shutdown", unsafe { ffi::mc_context_shutdown(self.as_raw()) });
        drop(dispatch);
        self.state.panics.resume();
        result
    }

    /// Close explicitly to observe shutdown errors. Repeated closes succeed.
    pub fn close(&mut self) -> Result<()> {
        dispatch_boundary("close")?;
        let dispatch = self.prepare_shutdown()?;
        let mut handle = self.as_raw();
        let result = check("destroy context", unsafe { ffi::mc_context_destroy(&mut handle) });
        self.state.handle.set(handle);
        drop(dispatch);
        self.state.panics.resume();
        result
    }

    fn prepare_shutdown(&self) -> Result<DispatchGuard<'_>> {
        let dispatch = DispatchGuard::enter(&self.state.dispatching)?;
        if !self.state.running.get() {
            return Ok(dispatch);
        }

        self.state.running.set(false);
        Ok(dispatch)
    }

    pub(crate) fn ensure_running(&self) -> Result<()> {
        if self.state.running.get() && !self.as_raw().is_null() {
            Ok(())
        } else {
            Err(Error::binding(ErrorKind::Closed, "access runtime", "context is stopped or closed"))
        }
    }

    pub(crate) fn submit<T: 'static>(
        &self,
        operation: &'static str,
        callback: impl FnOnce(Result<T>) + 'static,
        call: impl FnOnce(*mut c_void, *mut ffi::mc_request_id) -> i32,
    ) -> Result<Request> {
        self.ensure_running().map_err(|mut error| {
            error.operation = operation;
            error
        })?;

        let finished = Rc::new(Cell::new(false));
        let pending = Box::new(Pending {
            operation,
            callback: Box::new(callback),
            finished: finished.clone(),
            panics: self.state.panics.clone(),
        });
        let data = Box::into_raw(pending);
        let mut id = 0;
        let status = call(data.cast(), &mut id);
        if status != 0 {
            /* rejected submissions never call back; reclaim their closure now. */
            unsafe {
                drop(Box::from_raw(data));
            }
            check(operation, status)?;
        }

        Ok(Request {
            id,
            state: Rc::downgrade(&self.state),
            finished,
        })
    }
}

impl Drop for Context {
    fn drop(&mut self) {
        /* unlike explicit close, Drop cannot return Busy and leave ownership
        with its caller. abort before native teardown can wait on this hook. */
        if wake_active() {
            std::process::abort();
        }

        /* safe Rust cannot move this runtime to another thread or release it
        during a borrowed dispatch. an unexpected native refusal must not free
        callback storage still referenced by native workers. */
        let Ok(dispatch) = self.prepare_shutdown() else {
            std::process::abort();
        };
        let mut handle = self.as_raw();
        if unsafe { ffi::mc_context_destroy(&mut handle) } != 0 {
            std::process::abort();
        }
        self.state.handle.set(ptr::null_mut());
        drop(dispatch);

        if !std::thread::panicking() {
            self.state.panics.resume();
        }
    }
}

/// A handle for waiting and cancellation. Dropping it leaves
/// the callback scheduled. Cancellation still delivers one terminal completion;
/// InFlight/OutcomeUnknown must not be interpreted as a rolled back mutation.
/// Not Clone or Copy; it can outlive its Context and reports Closed safely.
pub struct Request {
    id: ffi::mc_request_id,
    state: Weak<State>,
    finished: Rc<Cell<bool>>,
}

impl Request {
    /// Native request ID for interoperability and diagnostics.
    pub fn id(&self) -> u64 {
        self.id
    }
    /// Whether the terminal callback has started, including during that callback.
    pub fn is_finished(&self) -> bool {
        self.finished.get()
    }
    /// Request cancellation. Completion still runs once; InFlight means a mutation cannot be recalled.
    pub fn cancel(&self) -> Result<()> {
        let state = self
            .state
            .upgrade()
            .filter(|s| s.running.get() && !s.handle.get().is_null())
            .ok_or_else(|| {
            Error::binding(ErrorKind::Closed, "cancel request", "context is closed")
        })?;
        check("cancel request", unsafe { ffi::mc_request_cancel(state.handle.get(), self.id) })
    }
}
pub(crate) struct Pending<T> {
    operation: &'static str,
    callback: Box<dyn FnOnce(Result<T>)>,
    finished: Rc<Cell<bool>>,
    panics: Panics,
}

impl<T> Pending<T> {
    /* completion owns userdata exactly once, including cancellation/shutdown.
    mark completion before user code so reentrant inspection sees terminal state. */
    pub(crate) unsafe fn finish(data: *mut c_void, result: impl FnOnce() -> Result<T>) {
        let pending = unsafe { Box::from_raw(data.cast::<Self>()) };
        pending.finished.set(true);
        pending.panics.clone().run(|| {
            let result = result().map_err(|mut error| {
                error.operation = pending.operation;
                error
            });
            (pending.callback)(result);
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{
        cell::RefCell,
        sync::atomic::{AtomicBool, Ordering},
    };

    thread_local! {
        static OWNER: RefCell<Option<Context>> = const { RefCell::new(None) };
    }

    #[test]
    fn wake_hook_rejects_dispatch_and_teardown_before_entering_native_code() {
        /* a hook can reach a context through thread-local application state,
        even without capturing a non-Send owner. reject that safe Rust path
        before native shutdown can wait for the currently executing hook. */
        let context = Context::builder().services(Services::NONE).build().unwrap();
        OWNER.with(|owner| *owner.borrow_mut() = Some(context));
        let called = Arc::new(AtomicBool::new(false));
        let output = called.clone();
        let mut signal = Signal {
            panics: Panics::default(),
            wake: crate::Wake::Callback(Box::new(move || {
                OWNER.with(|owner| {
                    let mut owner = owner.borrow_mut();
                    let context = owner.as_mut().unwrap();
                    assert_eq!(context.dispatch().unwrap_err().kind, ErrorKind::Busy);
                    assert_eq!(context.wait_and_dispatch().unwrap_err().kind, ErrorKind::Busy);
                    assert_eq!(context.shutdown().unwrap_err().kind, ErrorKind::Busy);
                    assert_eq!(context.close().unwrap_err().kind, ErrorKind::Busy);
                });
                output.store(true, Ordering::Relaxed);
            })),
        };
        unsafe {
            wake(ptr::from_mut(&mut signal).cast());
        }
        signal.panics.resume();
        assert!(called.load(Ordering::Relaxed));
        OWNER.with(|owner| {
            let mut context = owner.borrow_mut().take().unwrap();
            context.dispatch().unwrap();
            context.close().unwrap();
        });
    }
}
