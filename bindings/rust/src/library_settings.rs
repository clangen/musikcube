use crate::{
    Error, ErrorKind, RemoteEncoder, RemoteSessionOptions, RemoteTranscoding, Result,
    error::{c_string, check, copy_c_string},
    ffi,
};
use std::{collections::HashSet, ffi::c_void, ptr};

/// The permanent default local library, even when its tab is hidden.
pub const DEFAULT_LOCAL_LIBRARY_ID: u64 = ffi::MC_DEFAULT_LOCAL_LIBRARY_ID as u64;

fn invalid(message: &str) -> Error {
    Error::binding(ErrorKind::InvalidArgument, "library settings", message)
}

/// A saved server. The password is deliberately excluded from diagnostics.
#[derive(Clone, PartialEq, Eq)]
pub struct SavedRemoteLibrary {
    /// Positive ID unique across all saved libraries.
    pub id: u64,
    /// Optional display name.
    pub name: String,
    /// Transcoding policy.
    pub streaming: RemoteTranscoding,
    /// Preferred encoder.
    pub encoder: RemoteEncoder,
    /// Target bitrate in kbps.
    pub bitrate: u32,
    /// Server hostname or address.
    pub host: String,
    /// Password in memory.
    pub password: String,
    /// WebSocket port.
    pub metadata_port: u16,
    /// HTTP audio port.
    pub audio_port: u16,
    /// Use TLS for both connections.
    pub tls: bool,
    /// Allow an untrusted audio certificate.
    pub allow_untrusted: bool,
    /// Resolve the local server at connection time.
    pub connect_local: bool,
    /// Control playback on the server.
    pub control_playback_on_server: bool,
}
impl Default for SavedRemoteLibrary {
    fn default() -> Self {
        Self {
            id: 1,
            name: String::new(),
            streaming: RemoteTranscoding::Original,
            encoder: RemoteEncoder::Mp3,
            bitrate: 128,
            host: String::new(),
            password: String::new(),
            metadata_port: ffi::MC_REMOTE_DEFAULT_WEBSOCKET_PORT as u16,
            audio_port: ffi::MC_REMOTE_DEFAULT_HTTP_PORT as u16,
            tls: false,
            allow_untrusted: false,
            connect_local: false,
            control_playback_on_server: false,
        }
    }
}
impl SavedRemoteLibrary {
    /// Display title with a host fallback.
    pub fn title(&self) -> &str {
        if !self.name.is_empty() {
            &self.name
        } else if self.connect_local {
            "Local server"
        } else {
            &self.host
        }
    }

    /// Connection options for this server.
    pub fn options(&self) -> RemoteSessionOptions<'_> {
        RemoteSessionOptions {
            host: self.host.trim(),
            password: &self.password,
            websocket_port: self.metadata_port,
            http_port: self.audio_port,
            websocket_tls: self.tls,
            http_tls: self.tls,
            allow_untrusted_http_certificate: self.allow_untrusted,
            transcoding: self.streaming,
            encoder: self.encoder,
            bitrate_kbps: self.bitrate,
            ..Default::default()
        }
    }

    /// Whether the current session can be reused.
    pub fn same_session(&self, other: &Self) -> bool {
        self.connect_local == other.connect_local
            && (self.connect_local
                || (self.identity() == other.identity()
                    && self.password == other.password
                    && self.allow_untrusted == other.allow_untrusted))
            && self.streaming == other.streaming
            && (self.streaming == RemoteTranscoding::Original
                || (self.encoder == other.encoder
                    && (self.encoder == RemoteEncoder::Flac || self.bitrate == other.bitrate)))
    }

    /// Clear saved trust and credentials after changing endpoints.
    pub fn endpoint_changed(&mut self, saved: Option<&Self>) {
        self.allow_untrusted = false;
        /* never forward a saved password to a different host. keep a new
        password if the user enters it before setting ports or enabling TLS. */
        if saved.is_some_and(|s| self.password == s.password) {
            self.password.clear();
        }
    }

    /// Endpoint identifier without credentials.
    pub fn identity(&self) -> String {
        format!(
            "{}:{}:{}:{}",
            self.host.trim().to_lowercase(),
            self.metadata_port,
            self.audio_port,
            self.tls
        )
    }

    /// Check the connection settings before use.
    pub fn validate(&self) -> Result<()> {
        if self.host.contains(['\n', '\r', '\0'])
            || (!self.connect_local
                && (self.host.trim_matches(' ').is_empty()
                    || self.metadata_port == 0
                    || self.audio_port == 0))
        {
            return Err(invalid("Enter a host and valid port numbers."));
        }
        if self.name.contains(['\n', '\r', '\0'])
            || self.password.contains('\0')
            || !(1..=9998).contains(&self.bitrate)
        {
            return Err(invalid("Invalid connection name, password or bitrate."));
        }
        Ok(())
    }
}

/// Scan preferences for one local library. Both options default to true.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct LocalLibraryOptions {
    /// Ask the application to scan this library when it opens at startup.
    pub scan_on_startup: bool,
    /// Remove tracks whose files are missing during a full scan.
    pub remove_missing_files: bool,
}

impl Default for LocalLibraryOptions {
    fn default() -> Self {
        Self {
            scan_on_startup: true,
            remove_missing_files: true,
        }
    }
}

impl LocalLibraryOptions {
    fn from_raw(options: ffi::mc_local_library_options) -> Self {
        Self {
            scan_on_startup: options.scan_on_startup,
            remove_missing_files: options.remove_missing_files,
        }
    }

    fn raw(self) -> ffi::mc_local_library_options {
        ffi::mc_local_library_options {
            scan_on_startup: self.scan_on_startup,
            remove_missing_files: self.remove_missing_files,
        }
    }
}

/// A named local library. The default local library has no entry in this list.
#[derive(Clone, PartialEq, Eq)]
pub struct SavedLocalLibrary {
    /// Positive ID unique across all saved libraries.
    pub id: u64,
    /// Unique display name.
    pub name: String,
    /// Absolute UTF-8 path to the directory containing musik.db.
    pub directory: String,
    /// Scan preferences for this library.
    pub options: LocalLibraryOptions,
}

/// Saved local and remote libraries and the ordered open tabs.
#[derive(Clone, PartialEq, Eq)]
pub struct LibrarySettings {
    /// All saved servers.
    pub servers: Vec<SavedRemoteLibrary>,
    /// Additional local libraries, including hidden ones.
    pub locals: Vec<SavedLocalLibrary>,
    /// Ordered open library IDs. Include [DEFAULT_LOCAL_LIBRARY_ID] to show the default tab.
    pub tabs: Vec<u64>,
    /// The selected open ID.
    pub selected: u64,
    /// Scan preferences for the default local library, even when its tab is hidden.
    pub default_local: LocalLibraryOptions,
}

impl Default for LibrarySettings {
    fn default() -> Self {
        Self {
            servers: vec![],
            locals: vec![],
            tabs: vec![DEFAULT_LOCAL_LIBRARY_ID],
            selected: DEFAULT_LOCAL_LIBRARY_ID,
            default_local: LocalLibraryOptions::default(),
        }
    }
}

impl LibrarySettings {
    /// Look up a remote server by ID.
    pub fn remote(&self, id: u64) -> Option<&SavedRemoteLibrary> {
        self.servers.iter().find(|s| s.id == id)
    }

    /// Look up a named local library by ID.
    pub fn local(&self, id: u64) -> Option<&SavedLocalLibrary> {
        self.locals.iter().find(|s| s.id == id)
    }

    /// Display title for a library.
    pub fn title(&self, id: u64) -> &str {
        self.remote(id)
            .map(SavedRemoteLibrary::title)
            .or_else(|| self.local(id).map(|local| local.name.as_str()))
            .unwrap_or("Local")
    }

    /// Show or hide a tab. Closing the last tab reopens the default local library.
    pub fn set_open(&mut self, id: u64, open: bool) {
        if open {
            if !self.tabs.contains(&id) {
                self.tabs.push(id);
            }
        } else {
            self.tabs.retain(|tab| *tab != id);
            if self.tabs.is_empty() {
                self.tabs.push(DEFAULT_LOCAL_LIBRARY_ID);
            }
            if self.selected == id {
                self.selected = if self.tabs.contains(&DEFAULT_LOCAL_LIBRARY_ID) {
                    DEFAULT_LOCAL_LIBRARY_ID
                } else {
                    self.tabs[0]
                };
            }
        }
    }

    /// Check the library IDs, titles and open tabs before applying edits to live sessions.
    pub fn validate(&self) -> Result<()> {
        let mut names = HashSet::from(["local".to_string()]);
        let mut ids = HashSet::from([DEFAULT_LOCAL_LIBRARY_ID]);
        let mut register = |id: u64, title: &str| {
            if id >= i32::MAX as u64 || !ids.insert(id) {
                return Err(invalid("Invalid or duplicate library ID."));
            }
            if title.trim_matches(' ').is_empty() || !names.insert(title.to_ascii_lowercase()) {
                return Err(invalid("Library names must be nonempty and unique."));
            }
            Ok(())
        };
        for server in &self.servers {
            server.validate()?;
            register(server.id, server.title())?;
        }
        for local in &self.locals {
            register(local.id, &local.name)?;
            if !std::path::Path::new(&local.directory).is_absolute() {
                return Err(invalid("Local library directories must be absolute."));
            }
        }
        if !self.tabs.contains(&self.selected) || !self.tabs.iter().all(|id| ids.remove(id)) {
            return Err(invalid("Invalid saved library tabs."));
        }
        Ok(())
    }

    /// Read the shared settings and the revision needed to save changes.
    pub fn load() -> Result<(Self, u64)> {
        unsafe extern "C" fn read(data: *mut c_void, raw: *const ffi::mc_library_settings) {
            let snapshot = unsafe { &*raw };
            let output = unsafe { &mut *data.cast::<Result<(LibrarySettings, u64)>>() };
            *output = LibrarySettings::copy_snapshot(snapshot)
                .map(|settings| (settings, snapshot.revision));
        }
        let mut output: Result<(Self, u64)> = Err(invalid("Missing library settings."));
        check("read library settings", unsafe {
            ffi::mc_library_settings_read(Some(read), ptr::from_mut(&mut output).cast())
        })?;
        output
    }

    fn copy_snapshot(raw: &ffi::mc_library_settings) -> Result<Self> {
        let mut servers = Vec::with_capacity(raw.server_count);
        for index in 0..raw.server_count {
            let row = unsafe { &*raw.servers.add(index) };
            let options = unsafe { &*row.options };
            servers.push(SavedRemoteLibrary {
                id: row.id as u64,
                name: unsafe { copy_c_string(row.name)? },
                host: unsafe { copy_c_string(options.host)? },
                password: unsafe { copy_c_string(options.password)? },
                metadata_port: options.websocket_port,
                audio_port: options.http_port,
                tls: options.websocket_tls,
                allow_untrusted: options.http_tls_allow_untrusted_certificate != 0,
                connect_local: row.connect_local,
                control_playback_on_server: row.control_playback,
                streaming: match options.transcode_mode {
                    ffi::MC_REMOTE_TRANSCODE_ORIGINAL => RemoteTranscoding::Original,
                    ffi::MC_REMOTE_TRANSCODE_UNRECOGNIZED => RemoteTranscoding::Unrecognized,
                    ffi::MC_REMOTE_TRANSCODE_ALWAYS => RemoteTranscoding::Always,
                    _ => return Err(invalid("Unknown streaming mode.")),
                },
                encoder: match options.transcoder_format {
                    ffi::MC_REMOTE_TRANSCODER_MP3 => RemoteEncoder::Mp3,
                    ffi::MC_REMOTE_TRANSCODER_OPUS => RemoteEncoder::Opus,
                    ffi::MC_REMOTE_TRANSCODER_OGG => RemoteEncoder::Vorbis,
                    ffi::MC_REMOTE_TRANSCODER_FLAC => RemoteEncoder::Flac,
                    ffi::MC_REMOTE_TRANSCODER_AAC => RemoteEncoder::Aac,
                    _ => return Err(invalid("Unknown encoder.")),
                },
                bitrate: options.transcoder_bitrate_kbps,
            });
        }
        let mut locals = Vec::with_capacity(raw.local_count);
        for index in 0..raw.local_count {
            let row = unsafe { &*raw.locals.add(index) };
            locals.push(SavedLocalLibrary {
                id: row.id as u64,
                name: unsafe { copy_c_string(row.name)? },
                directory: unsafe { copy_c_string(row.directory)? },
                options: LocalLibraryOptions::from_raw(row.options),
            });
        }
        let tabs = unsafe { std::slice::from_raw_parts(raw.tabs, raw.tab_count) };
        Ok(Self {
            servers,
            locals,
            tabs: tabs.iter().map(|&id| id as u64).collect(),
            selected: raw.selected as u64,
            default_local: LocalLibraryOptions::from_raw(raw.default_local),
        })
    }

    /// Save a snapshot. The revision advances only after a successful write.
    pub fn save(&self, revision: &mut u64) -> Result<()> {
        let id = |value| i32::try_from(value).map_err(|_| invalid("Invalid library ID."));
        let tabs = self.tabs.iter().copied().map(id).collect::<Result<Vec<_>>>()?;
        let mut storage = Vec::with_capacity(self.servers.len());
        let mut rows = Vec::with_capacity(self.servers.len());
        for server in &self.servers {
            let name = c_string(&server.name)?;
            let host = c_string(&server.host)?;
            let password = c_string(&server.password)?;
            let options = server.options().raw(&host, &password);
            storage.push((name, host, password, options));
        }
        for (server, (name, _, _, options)) in self.servers.iter().zip(&storage) {
            rows.push(ffi::mc_saved_remote_library {
                id: id(server.id)?,
                name: name.as_ptr(),
                options,
                connect_local: server.connect_local,
                control_playback: server.control_playback_on_server,
            });
        }
        /* keep the UTF-8 strings alive until the synchronous save returns. */
        let mut local_strings = Vec::with_capacity(self.locals.len());
        let mut locals = Vec::with_capacity(self.locals.len());
        for local in &self.locals {
            let name = c_string(&local.name)?;
            let directory = c_string(&local.directory)?;
            locals.push(ffi::mc_saved_local_library {
                id: id(local.id)?,
                name: name.as_ptr(),
                directory: directory.as_ptr(),
                options: local.options.raw(),
            });
            local_strings.push((name, directory));
        }
        let mut raw = ffi::mc_library_settings {
            servers: rows.as_ptr(),
            server_count: rows.len(),
            locals: locals.as_ptr(),
            local_count: locals.len(),
            tabs: tabs.as_ptr(),
            tab_count: tabs.len(),
            selected: id(self.selected)?,
            revision: *revision,
            default_local: self.default_local.raw(),
        };
        check("save library settings", unsafe { ffi::mc_library_settings_save(&mut raw) })?;
        *revision = raw.revision;
        Ok(())
    }
}
