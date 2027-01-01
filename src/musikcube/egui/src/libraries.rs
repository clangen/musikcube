use crate::musikcore::Result;
pub use ::musikcore::DEFAULT_LOCAL_LIBRARY_ID as LOCAL;
pub use ::musikcore::{
    RemoteEncoder as Encoder, RemoteTranscoding as Streaming, SavedRemoteLibrary as Server,
};
use std::path::PathBuf;

pub fn next_id(settings: &::musikcore::LibrarySettings) -> u64 {
    settings
        .servers
        .iter()
        .map(|s| s.id)
        .chain(settings.locals.iter().map(|l| l.id))
        .max()
        .unwrap_or(LOCAL)
        + 1
}

pub const BITRATES: [u32; 7] = [64, 96, 128, 192, 196, 256, 320];

pub fn endpoint(server: &Server, context: &::musikcore::Context) -> Result<Server> {
    if !server.connect_local {
        return Ok(server.clone());
    }
    use ::musikcore::SettingValue;
    let fields = context
        .plugins()
        .settings(crate::settings::SERVER_ID)
        .map_err(|error| format!("Could not read the local server settings: {error}"))?;
    let mut endpoint = Server {
        host: "127.0.0.1".into(),
        password: String::new(),
        tls: false,
        allow_untrusted: false,
        ..server.clone()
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

pub(crate) fn appearance_path() -> PathBuf {
    let directory =
        |name| std::env::var_os(name).filter(|value| !value.is_empty()).map(PathBuf::from);
    let base = directory("MUSIKCUBE_GUI_CONFIG").unwrap_or_else(|| {
        directory("XDG_CONFIG_HOME")
            .or_else(|| {
                if cfg!(windows) {
                    directory("APPDATA")
                } else {
                    None
                }
            })
            .unwrap_or_else(|| directory("HOME").unwrap_or_default().join(".config"))
            .join("musikcube")
    });
    base.join("egui-appearance.json")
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
}
