#![doc = include_str!("../README.md")]
#![deny(missing_docs)]

#[allow(dead_code, non_camel_case_types, non_upper_case_globals, missing_docs)]
/// Generated C declarations. Unsafe calls require following the C SDK contracts.
pub mod ffi {
    include!(concat!(env!("OUT_DIR"), "/musikcore.rs"));
}

mod context;
mod keys;
pub use keys::{TrackField, track_fields};
mod subscriptions;
pub use subscriptions::{EventSource, Subscription};
mod equalizer;
mod error;
mod events;
mod indexer;
mod library;
mod library_settings;
mod logging;
mod online;
mod output;
mod playback;
mod player;
mod plugins;
mod remote;
mod resources;
mod settings;
mod status;

pub use context::{Context, ContextBuilder, QueryLimits, Request, Services};
pub use equalizer::{EQUALIZER_BAND_COUNT, Equalizer, EqualizerBand, EqualizerState};
pub use error::{Error, ErrorKind, Result};
pub use events::{ContextEvent, ContextEvents, PlaylistEvent, PlaylistEvents};
pub use indexer::{Indexer, IndexerEvent, IndexerState, Scan};
pub use library::{
    Album, Category, CategoryNameQuery, CategoryPage, CategorySelection, Library, LibraryAccess,
    LibraryFilter, LibraryKind, LibraryScope, LibrarySource, MAX_FILTER_SELECTIONS, Playlist,
    PlaylistId, PlaylistKind, RelatedCategoriesQuery, Search, SearchMode, Sort, SourceId, TrackId,
    TrackList, TrackPage, TrackRange, TrackRef, TrackRow, predicates,
};
pub use library_settings::{
    DEFAULT_LOCAL_LIBRARY_ID, LibrarySettings, LocalLibraryOptions, SavedLocalLibrary,
    SavedRemoteLibrary,
};
pub use logging::{LogEntry, LogLevel};
pub use online::LastfmLink;
pub use output::{
    Output, OutputConfiguration, OutputDevice, OutputDeviceSelection, OutputTransport,
};
pub use playback::{
    GainSettings, InsertPosition, PlayQueue, Playback, PlaybackAvailability, PlaybackCommand,
    PlaybackDestination, PlaybackEvent, PlaybackState, PlaybackStatus, PlaybackTransportState,
    RepeatMode, ReplayGain, StreamState, TrackAction, Volume,
};
pub use player::{Player, PlayerSnapshot, PlayerState};
pub use plugins::{PluginInfo, PluginSetting, Plugins};
pub use remote::{
    RemoteEncoder, RemoteSession, RemoteSessionOptions, RemoteState, RemoteSubscription,
    RemoteTranscoding,
};
pub use resources::{Locale, PathKind, SPECTRUM_BINS, Spectrum, Visualizers};
pub use settings::{SettingKey, SettingScope, SettingValue, Settings};
pub use status::{
    LibraryCapabilities, LibraryConnection, LibraryConnectionError, LibraryStatus, SelectedLibrary,
};

/// C ABI version used to generate this binding. Context creation requests it
/// explicitly so a mismatched runtime fails before services are exposed.
pub const ABI_VERSION: u32 = ffi::MC_BINDINGS_ABI_VERSION;

/// Signal a host event loop without running callbacks. The signal may run on
/// a native worker: it must be quick and must not dispatch or destroy Context.
/// Panics are caught and resumed by a later explicit dispatch/shutdown/close.
pub enum Wake {
    /// Signal a thread-safe event loop hook. It must return promptly.
    Callback(Box<dyn Fn() + Send + Sync>),
    /// Unpark a host thread that drives dispatch.
    Thread(std::thread::Thread),
}

pub(crate) fn view(value: &str) -> ffi::mc_string_view {
    ffi::mc_string_view {
        data: value.as_ptr().cast(),
        length: value.len(),
    }
}

/// Plugin directory from the SDK selected at build time. Applications may
/// override it when packaging their own relocatable runtime.
pub fn default_plugin_directory() -> &'static std::path::Path {
    std::path::Path::new(env!("MUSIKCORE_DEFAULT_PLUGIN_DIR"))
}

/// Read the ABI version exported by the loaded native library. This is the C
/// interface version, separate from the app/server version such as 4.0.0.
pub fn runtime_abi_version() -> u32 {
    unsafe { ffi::mc_abi_version() }
}
