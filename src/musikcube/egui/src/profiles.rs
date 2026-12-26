use crate::musikcore::Result;
use serde::{Deserialize, Serialize};
use std::{
    collections::HashSet,
    path::{Path, PathBuf},
};

pub const LOCAL: u64 = 0;
pub const BITRATES: [u32; 6] = [64, 96, 128, 196, 256, 320];

#[derive(Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
pub enum Streaming {
    #[default]
    Original,
    Unrecognized,
    Always,
}

#[derive(Clone, Copy, Default, PartialEq, Eq, Serialize, Deserialize)]
pub enum Encoder {
    #[default]
    Mp3,
    Opus,
    Vorbis,
    Flac,
    Aac,
}

#[derive(Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(default)]
pub struct Server {
    pub id: u64,
    pub name: String,
    pub streaming: Streaming,
    pub encoder: Encoder,
    pub bitrate: u32,
    pub host: String,
    pub password: String,
    pub metadata_port: u16,
    pub audio_port: u16,
    pub tls: bool,
    pub allow_untrusted: bool,
    pub connect_local: bool,
    pub control_playback_on_server: bool,
}
impl Default for Server {
    fn default() -> Self {
        Self {
            id: 1,
            name: String::new(),
            streaming: Streaming::Original,
            encoder: Encoder::Mp3,
            bitrate: 128,
            host: String::new(),
            password: String::new(),
            metadata_port: 7905,
            audio_port: 7906,
            tls: false,
            allow_untrusted: false,
            connect_local: false,
            control_playback_on_server: false,
        }
    }
}
impl Server {
    pub fn title(&self) -> &str {
        if !self.name.trim().is_empty() {
            self.name.trim()
        } else if self.connect_local {
            "Local server"
        } else {
            self.host.trim()
        }
    }

    pub fn transcoding(&self) -> ::musikcore::RemoteTranscoding {
        use ::musikcore::{RemoteEncoder as Codec, RemoteTranscoding as Mode};
        let codec = match self.encoder {
            Encoder::Mp3 => Codec::Mp3,
            Encoder::Opus => Codec::Opus,
            Encoder::Vorbis => Codec::Vorbis,
            Encoder::Flac => Codec::Flac,
            Encoder::Aac => Codec::Aac,
        };
        match self.streaming {
            Streaming::Original => Mode::Original,
            Streaming::Unrecognized => Mode::Unrecognized(codec),
            Streaming::Always => Mode::Always(codec),
        }
    }

    pub fn same_session(&self, other: &Self) -> bool {
        self.connect_local == other.connect_local
            && (self.connect_local
                || (self.identity() == other.identity()
                    && self.password == other.password
                    && self.allow_untrusted == other.allow_untrusted))
            && self.transcoding() == other.transcoding()
            && (self.streaming == Streaming::Original
                || self.encoder == Encoder::Flac
                || self.bitrate == other.bitrate)
    }

    pub fn endpoint_changed(&mut self, saved: Option<&Self>) {
        self.allow_untrusted = false;
        /* never forward a saved password to a different host. keep a new
        password if the user enters it before setting ports or enabling TLS. */
        if saved.is_some_and(|s| self.password == s.password) {
            self.password.clear();
        }
    }

    pub fn identity(&self) -> String {
        format!(
            "{}:{}:{}:{}",
            self.host.trim().to_lowercase(),
            self.metadata_port,
            self.audio_port,
            self.tls
        )
    }
    pub fn validate(&self) -> Result<()> {
        if self.host.contains(['\n', '\r', '\0'])
            || (!self.connect_local
                && (self.host.trim().is_empty() || self.metadata_port == 0 || self.audio_port == 0))
        {
            return Err("Enter a host and valid port numbers.".into());
        }
        if self.name.contains(['\n', '\r', '\0'])
            || self.password.contains('\0')
            || !BITRATES.contains(&self.bitrate)
        {
            return Err("Invalid connection name, password or bitrate.".into());
        }
        Ok(())
    }
    pub fn endpoint(&self, context: &::musikcore::Context) -> Result<Self> {
        if !self.connect_local {
            return Ok(self.clone());
        }
        use ::musikcore::SettingValue;
        let fields = context
            .plugins()
            .settings(crate::settings::SERVER_ID)
            .map_err(|error| format!("Could not read the local server settings: {error}"))?;
        let mut endpoint = Self {
            host: "127.0.0.1".into(),
            ..Self::default()
        };
        for field in fields {
            match (field.key.as_str(), field.value) {
                ("use_ipv6", SettingValue::Boolean(true)) => endpoint.host = "localhost".into(),
                ("password", SettingValue::Text(value)) => endpoint.password = value,
                ("websocket_server_port", SettingValue::Integer(value)) => {
                    endpoint.metadata_port =
                        u16::try_from(value).ok().filter(|port| *port != 0).unwrap_or(7905);
                }
                ("http_server_port", SettingValue::Integer(value)) => {
                    endpoint.audio_port =
                        u16::try_from(value).ok().filter(|port| *port != 0).unwrap_or(7906);
                }
                _ => {}
            }
        }
        Ok(endpoint)
    }
    pub fn decode(data: &str) -> Result<Self> {
        // The password is the entire remainder, including any line breaks.
        let (version, data) = data.split_once('\n').ok_or("Invalid saved server settings.")?;
        let version = version.trim_end_matches('\r');
        let mut parts = data.splitn(
            if version == "musikcube-server-v3" {
                8
            } else {
                6
            },
            '\n',
        );
        let fields: Vec<_> =
            parts.by_ref().take(5).map(|line| line.trim_end_matches('\r')).collect();
        let (connect_local, control_playback_on_server) = if version == "musikcube-server-v3" {
            (
                parts.next().is_some_and(|value| value.trim_end_matches('\r') == "true"),
                parts.next().is_some_and(|value| value.trim_end_matches('\r') == "true"),
            )
        } else {
            (false, false)
        };
        let remainder = parts.next();
        let password = match (version, remainder) {
            ("musikcube-server-v1", None | Some("")) => "",
            ("musikcube-server-v2" | "musikcube-server-v3", Some(password)) => password,
            _ => return Err("Invalid saved server settings.".into()),
        };
        let [host, metadata_port, audio_port, tls, allow_untrusted] = fields.as_slice() else {
            return Err("Invalid saved server settings.".into());
        };
        let server = Self {
            host: (*host).into(),
            password: password.into(),
            metadata_port: metadata_port.parse().map_err(|_| "Invalid metadata port")?,
            audio_port: audio_port.parse().map_err(|_| "Invalid audio port")?,
            tls: *tls == "true",
            allow_untrusted: *allow_untrusted == "true",
            connect_local,
            control_playback_on_server,
            ..Self::default()
        };
        server.validate()?;
        Ok(server)
    }
    #[cfg(test)]
    pub fn encode(&self) -> String {
        format!(
            "musikcube-server-v3\n{}\n{}\n{}\n{}\n{}\n{}\n{}\n{}",
            self.host.trim(),
            self.metadata_port,
            self.audio_port,
            self.tls,
            self.tls && self.allow_untrusted,
            self.connect_local,
            self.control_playback_on_server,
            self.password
        )
    }
}

#[derive(Clone, PartialEq, Eq, Serialize, Deserialize)]
pub struct Profiles {
    pub servers: Vec<Server>,
    pub tabs: Vec<u64>,
    pub selected: u64,
}
impl Default for Profiles {
    fn default() -> Self {
        Self {
            servers: vec![],
            tabs: vec![LOCAL],
            selected: LOCAL,
        }
    }
}

impl Profiles {
    pub fn get(&self, id: u64) -> Option<&Server> {
        self.servers.iter().find(|s| s.id == id)
    }
    pub fn title(&self, id: u64) -> &str {
        self.get(id).map_or("Local", Server::title)
    }
    pub fn set_open(&mut self, id: u64, open: bool) {
        if open {
            if !self.tabs.contains(&id) {
                self.tabs.push(id);
            }
        } else if id != LOCAL {
            self.tabs.retain(|tab| *tab != id);
            if self.selected == id {
                self.selected = LOCAL;
            }
        }
    }
    pub fn validate(&self) -> Result<()> {
        let mut names = HashSet::from(["local".to_string()]);
        let mut ids = HashSet::from([LOCAL]);
        for server in &self.servers {
            server.validate()?;
            if !ids.insert(server.id) || !names.insert(server.title().to_lowercase()) {
                return Err("Connection names must be unique.".into());
            }
        }
        if !self.tabs.contains(&LOCAL)
            || !self.tabs.contains(&self.selected)
            || !self.tabs.iter().all(|id| ids.remove(id))
        {
            return Err("Invalid saved library tabs.".into());
        }
        Ok(())
    }

    fn paths() -> (PathBuf, Option<PathBuf>) {
        let directory =
            |name| std::env::var_os(name).filter(|value| !value.is_empty()).map(PathBuf::from);
        if let Some(base) = directory("MUSIKCUBE_GUI_CONFIG") {
            return (base.join("server.conf"), None);
        }
        let base = directory("XDG_CONFIG_HOME")
            .or_else(|| {
                if cfg!(windows) {
                    directory("APPDATA")
                } else {
                    None
                }
            })
            .unwrap_or_else(|| directory("HOME").unwrap_or_default().join(".config"));
        (
            base.join("musikcube/apps/connections.json"),
            Some(base.join("musikcube-egui/server.conf")),
        )
    }

    pub(crate) fn appearance_path() -> PathBuf {
        Self::paths().0.with_file_name("egui-appearance.json")
    }

    pub fn load() -> Result<Self> {
        let (path, legacy) = Self::paths();
        Self::load_from(&path, legacy.as_deref())
    }

    fn load_from(path: &Path, legacy: Option<&Path>) -> Result<Self> {
        match std::fs::read_to_string(path) {
            Ok(data) => Self::decode(&data),
            Err(error) if error.kind() == std::io::ErrorKind::NotFound => match legacy {
                Some(old) => Self::load_from(old, None),
                None => Ok(Self::default()),
            },
            Err(error) => Err(error.to_string()),
        }
    }
    fn decode(data: &str) -> Result<Self> {
        let profiles = if data.starts_with("musikcube-server-") {
            Self {
                servers: vec![Server::decode(data)?],
                ..Self::default()
            }
        } else {
            serde_json::from_str(data)
                .map_err(|e| format!("Could not read saved connections: {e}"))?
        };
        profiles.validate()?;
        Ok(profiles)
    }
    pub fn save(&self, previous: &Self) -> Result<()> {
        let (path, legacy) = Self::paths();
        self.save_to(&path, legacy.as_deref(), previous)
    }
    fn save_to(&self, path: &Path, legacy: Option<&Path>, previous: &Self) -> Result<()> {
        self.validate()?;
        if Self::load_from(path, legacy)? != *previous {
            return Err("Connections changed in another app. Restart to load those changes.".into());
        }
        let directory = path.parent().ok_or("Invalid settings directory")?;
        std::fs::create_dir_all(directory).map_err(|e| e.to_string())?;
        let temporary = path.with_extension(format!("{}.tmp", std::process::id()));
        let result = (|| {
            let mut options = std::fs::OpenOptions::new();
            options.write(true).create_new(true);
            #[cfg(unix)]
            {
                use std::os::unix::fs::OpenOptionsExt;
                options.mode(0o600);
            }
            let mut file = options.open(&temporary).map_err(|e| e.to_string())?;
            serde_json::to_writer_pretty(&mut file, self).map_err(|e| e.to_string())?;
            file.sync_all().map_err(|e| e.to_string())?;
            drop(file);
            std::fs::rename(&temporary, path).map_err(|e| e.to_string())
        })();
        if result.is_err() {
            let _ = std::fs::remove_file(temporary);
        }
        result
    }
}

#[cfg(test)]
mod persistence_tests {
    use super::*;

    #[test]
    fn changing_endpoints_drops_saved_credentials_but_keeps_new_input() {
        let saved = Server {
            host: "music.example".into(),
            password: "fixture-secret".into(),
            tls: true,
            allow_untrusted: true,
            ..Default::default()
        };
        let mut draft = saved.clone();
        draft.host.push_str(".org");
        draft.endpoint_changed(Some(&saved));
        assert!(draft.password.is_empty());
        assert!(!draft.allow_untrusted);
        draft.password = "new input".into();
        draft.audio_port += 1;
        draft.endpoint_changed(Some(&saved));
        assert_eq!(draft.password, "new input");
    }

    #[test]
    fn old_profiles_keep_custom_endpoint_and_streaming_defaults() {
        let saved = Server::decode(
            "musikcube-server-v2\nmusic.example\n7905\n7906\nfalse\nfalse\nsecret\nline",
        )
        .unwrap();
        assert!(!saved.connect_local);
        assert!(!saved.control_playback_on_server);
        assert_eq!(saved.password, "secret\nline");
    }

    #[test]
    fn save_replaces_previous_connection_with_plaintext_password() {
        let directory = std::env::temp_dir().join(format!(
            "musikcube-settings-{}-{}",
            std::process::id(),
            std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap().as_nanos()
        ));
        std::fs::create_dir(&directory).unwrap();
        struct Cleanup(PathBuf);
        impl Drop for Cleanup {
            fn drop(&mut self) {
                let _ = std::fs::remove_dir_all(&self.0);
            }
        }
        let _cleanup = Cleanup(directory.clone());
        let path = directory.join("server.conf");
        std::fs::write(
            &path,
            Server {
                host: "old.example".into(),
                ..Default::default()
            }
            .encode(),
        )
        .unwrap();
        let server = Server {
            host: "new.example".into(),
            password: "fixture-secret".into(),
            metadata_port: 8905,
            audio_port: 8906,
            tls: true,
            allow_untrusted: true,
            connect_local: true,
            control_playback_on_server: true,
            ..Default::default()
        };
        let legacy = path;
        let path = directory.join("musikcube/apps/connections.json");
        let mut profiles = Profiles::load_from(&path, Some(&legacy)).unwrap();
        let original = profiles.clone();
        assert_eq!(profiles.title(1), "old.example");
        profiles.servers.push(Server {
            id: 2,
            name: "Home".into(),
            streaming: Streaming::Always,
            encoder: Encoder::Flac,
            ..server
        });
        profiles.tabs = vec![2, LOCAL, 1];
        profiles.selected = 2;
        profiles.save_to(&path, Some(&legacy), &original).unwrap();
        let saved = std::fs::read_to_string(&path).unwrap();
        assert!(saved.contains("fixture-secret"));
        assert!(Profiles::load_from(&path, Some(&legacy)).unwrap() == profiles);
        assert_eq!(Profiles::load_from(&legacy, None).unwrap().servers.len(), 1);
        let current = profiles.clone();
        profiles.set_open(2, false);
        assert_eq!(profiles.selected, LOCAL);
        assert!(profiles.save_to(&path, Some(&legacy), &original).is_err());
        profiles.servers[1].name = "OLD.example".into();
        assert!(profiles.save_to(&path, Some(&legacy), &current).is_err());
        assert_eq!(saved, std::fs::read_to_string(path).unwrap());
    }
}
