use crate::{Result, context::Panics, error::check, ffi};
use std::{ffi::c_void, marker::PhantomData, ptr, rc::Rc};

struct Callback<T> {
    call: Box<dyn Fn(&T)>,
    panics: Panics,
}

unsafe extern "C" fn receive<T>(data: *mut c_void, event: *const c_void) {
    let raw = data.cast::<Callback<T>>();

    /* a callback can drop its own subscription. retain its closure for the
    current invocation after native disconnection releases the registration. */
    unsafe {
        Rc::increment_strong_count(raw);
    }
    let callback = unsafe { Rc::from_raw(raw) };
    callback.panics.run(|| (callback.call)(unsafe { &*event.cast::<T>() }));
}

/// A typed, synchronous event source on one thread. This is useful for hosts
/// sharing the C subscription mechanism; engine service events instead arrive
/// through Context::dispatch. Not Clone, Copy, Send, or Sync.
///
/// Publishing calls subscribers in registration order before returning. The
/// event is only read during each callback and is never retained by the source.
///
/// ```
/// use musikcore::EventSource;
/// use std::{cell::Cell, rc::Rc};
/// let source = EventSource::<usize>::new()?;
/// let total = Rc::new(Cell::new(0));
/// let output = total.clone();
/// let subscription = source.subscribe(move |value| output.set(*value))?;
/// source.publish(&42)?;
/// assert_eq!(total.get(), 42);
/// drop(subscription);
/// # Ok::<(), musikcore::Error>(())
/// ```
pub struct EventSource<T: 'static> {
    raw: *mut ffi::mc_event_source,
    panics: Panics,
    _thread_and_type: PhantomData<Rc<T>>,
}

impl<T: 'static> EventSource<T> {
    /// Create an empty event source. No Context or runtime services are needed.
    pub fn new() -> Result<Self> {
        let mut raw = ptr::null_mut();
        check("create event source", unsafe { ffi::mc_event_source_create(&mut raw) })?;

        Ok(Self {
            raw,
            panics: Panics::default(),
            _thread_and_type: PhantomData,
        })
    }

    /// Register a callback until its Subscription is dropped. It may remove
    /// itself or other subscriptions. Reentrant publishes are allowed.
    pub fn subscribe(&self, callback: impl Fn(&T) + 'static) -> Result<Subscription<T>> {
        let callback = Rc::new(Callback {
            call: Box::new(callback),
            panics: self.panics.clone(),
        });
        let mut raw = ptr::null_mut();
        check("subscribe", unsafe {
            ffi::mc_event_source_subscribe(
                self.raw,
                Some(receive::<T>),
                Rc::as_ptr(&callback).cast_mut().cast(),
                &mut raw,
            )
        })?;

        Ok(Subscription {
            raw,
            _callback: callback,
        })
    }

    /// Deliver an event synchronously. A callback panic resumes here after the
    /// C delivery stack returns; other admitted callbacks still finish first.
    pub fn publish(&self, event: &T) -> Result<()> {
        let result = check("publish event", unsafe {
            ffi::mc_event_source_publish(self.raw, ptr::from_ref(event).cast())
        });
        self.panics.resume();
        result
    }
}

impl<T> Drop for EventSource<T> {
    fn drop(&mut self) {
        unsafe {
            ffi::mc_event_source_destroy(&mut self.raw);
        }
    }
}

/// An event subscription. Move-only; not Clone, Copy, Send, or Sync. Drop
/// disconnects it before releasing callback storage. It can outlive its source.
pub struct Subscription<T: 'static> {
    raw: *mut ffi::mc_subscription,
    _callback: Rc<Callback<T>>,
}

impl<T> Drop for Subscription<T> {
    fn drop(&mut self) {
        unsafe {
            ffi::mc_subscription_destroy(&mut self.raw);
        }
    }
}

/// Disconnect before dropping the storage used by a native callback.
#[derive(Default)]
pub(crate) struct Registration(pub(crate) *mut ffi::mc_subscription);

impl Drop for Registration {
    fn drop(&mut self) {
        unsafe { ffi::mc_unregister_listener(&mut self.0) }
    }
}
