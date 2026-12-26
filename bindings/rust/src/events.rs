use crate::subscriptions::Registration;
use crate::{Context, Library, PlaylistId, Result, Services, error::check, ffi};
use std::{cell::RefCell, ffi::c_void, ptr};

/// A saved playlist change. Its ID belongs to the observed library.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PlaylistEvent {
    /// The playlist's ordered track contents changed.
    ContentsChanged,
    /// A playlist was created.
    Created,
    /// A playlist was renamed.
    Renamed,
    /// A playlist was deleted.
    Deleted,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

/// A service change delivered by Context::dispatch. Reread the corresponding
/// service snapshot; library and equalizer notifications may be coalesced.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum ContextEvent {
    /// Selected library or connection state changed; reread library_status.
    LibraryChanged {
        /// True when library identity changed, rather than only connectivity.
        selection_changed: bool,
    },
    /// A playlist in the selected library changed.
    PlaylistChanged {
        /// The kind of playlist change.
        event: PlaylistEvent,
        /// ID in the observed library.
        id: i64,
    },
    /// Equalizer settings changed; reread its state.
    EqualizerChanged,
}

unsafe extern "C" fn library(data: *mut c_void, raw: *const ffi::mc_library_event) {
    if unsafe { (*raw).type_ } != ffi::MC_LIBRARY_CHANGED {
        return;
    }
    let selection_changed = unsafe { (*raw).payload.selection_changed };
    unsafe { &*data.cast::<RefCell<Vec<ContextEvent>>>() }.borrow_mut().push(
        ContextEvent::LibraryChanged {
            selection_changed,
        },
    );
}

unsafe extern "C" fn playlist(data: *mut c_void, raw: *const ffi::mc_playlist_event) {
    let (event, id) = decode_playlist(unsafe { &*raw });
    unsafe { &*data.cast::<RefCell<Vec<ContextEvent>>>() }.borrow_mut().push(
        ContextEvent::PlaylistChanged {
            event,
            id,
        },
    );
}

fn decode_playlist(raw: &ffi::mc_playlist_event) -> (PlaylistEvent, i64) {
    let kind = raw.type_;
    let event = match kind {
        ffi::MC_PLAYLIST_CONTENTS_CHANGED => PlaylistEvent::ContentsChanged,
        ffi::MC_PLAYLIST_CREATED => PlaylistEvent::Created,
        ffi::MC_PLAYLIST_RENAMED => PlaylistEvent::Renamed,
        ffi::MC_PLAYLIST_DELETED => PlaylistEvent::Deleted,
        v => PlaylistEvent::Unknown(v),
    };
    let id = match event {
        PlaylistEvent::Unknown(_) => 0,
        _ => unsafe { raw.payload.playlist_id },
    };
    (event, id)
}

/// Playlist changes for one library, delivered through a chosen context.
/// Dropping the subscription stops delivery and discards any remaining changes.
pub struct PlaylistEvents {
    registration: Registration,
    events: Box<RefCell<Vec<(PlaylistEvent, i64)>>>,
    library: Library,
}

impl PlaylistEvents {
    /// Drain the delivered changes. An unknown event has no known ID payload.
    pub fn take_events(&self) -> Vec<(PlaylistEvent, Option<PlaylistId>)> {
        self.events
            .take()
            .into_iter()
            .map(|(event, id)| (event, self.library.playlist_id_from_raw(id).ok()))
            .collect()
    }
}

impl Library {
    /// Watch this library even while the context is browsing a different one.
    pub fn playlist_events(&self, context: &Context) -> Result<PlaylistEvents> {
        unsafe extern "C" fn receive(data: *mut c_void, raw: *const ffi::mc_playlist_event) {
            let queue = unsafe { &*data.cast::<RefCell<Vec<(PlaylistEvent, i64)>>>() };
            queue.borrow_mut().push(decode_playlist(unsafe { &*raw }));
        }
        context.ensure_running()?;
        let mut view = PlaylistEvents {
            registration: Registration::default(),
            events: Box::default(),
            library: self.retain(),
        };
        check("observe library playlists", unsafe {
            ffi::mc_playlist_register_listener(
                context.as_raw(),
                self.as_raw(),
                Some(receive),
                ptr::from_mut(view.events.as_mut()).cast(),
                &mut view.registration.0,
            )
        })?;
        Ok(view)
    }
}

unsafe extern "C" fn equalizer(data: *mut c_void, raw: *const ffi::mc_equalizer_event) {
    if unsafe { (*raw).type_ } != ffi::MC_EQUALIZER_CHANGED {
        return;
    }
    unsafe { &*data.cast::<RefCell<Vec<ContextEvent>>>() }
        .borrow_mut()
        .push(ContextEvent::EqualizerChanged);
}

/// A service event subscription for one Context. Not Clone or Copy. Drop
/// unsubscribes and discards pending notifications. Each view receives its own events.
/// It can outlive the context, whose shutdown retires native delivery first.
pub struct ContextEvents {
    library: Registration,
    playlists: Registration,
    equalizer: Registration,
    events: Box<RefCell<Vec<ContextEvent>>>,
}

impl Context {
    /// Subscribe to library and playlist changes. Contexts with plugin services
    /// also receive equalizer changes. Drain take_events after dispatch.
    pub fn events(&self) -> Result<ContextEvents> {
        self.ensure_running()?;
        let mut view = ContextEvents {
            library: Registration::default(),
            playlists: Registration::default(),
            equalizer: Registration::default(),
            events: Box::new(RefCell::new(Vec::new())),
        };
        let data = ptr::from_mut(view.events.as_mut()).cast();
        check("observe library", unsafe {
            ffi::mc_library_register_listener(
                self.as_raw(),
                Some(library),
                data,
                &mut view.library.0,
            )
        })?;
        check("observe playlists", unsafe {
            ffi::mc_playlist_register_listener(
                self.as_raw(),
                ptr::null(),
                Some(playlist),
                data,
                &mut view.playlists.0,
            )
        })?;
        if self.services()?.contains(Services::PLUGINS) {
            check("observe equalizer", unsafe {
                ffi::mc_equalizer_register_listener(
                    self.as_raw(),
                    Some(equalizer),
                    data,
                    &mut view.equalizer.0,
                )
            })?;
        }
        Ok(view)
    }
}

impl ContextEvents {
    /// Take changes delivered since the previous drain.
    pub fn take_events(&self) -> Vec<ContextEvent> {
        self.events.take()
    }
}
