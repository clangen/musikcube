use crate::{musikcore::Result, settings::SERVER_ID};
use ::musikcore::{Context, Services, SettingKey, SettingScope, SettingValue};
use std::process::{Command, Stdio};

const MODE: SettingKey<bool> = SettingKey::boolean("RemoteLibraryConnectLocal");
const SAVE_QUEUE: SettingKey<bool> = SettingKey::boolean("SaveSessionOnExit");
const PROGRAM: SettingKey<String> = SettingKey::text("DaemonExecutablePath");
const METADATA: &str = "websocket_server_enabled";
const AUDIO: &str = "http_server_enabled";

pub fn enabled(core: &Context) -> Result<bool> {
    core.read_setting(MODE, false).map_err(|e| e.to_string())
}

/* settings handles need a live context even while the player context is
opening or closing. keep the daemon's queue out of both operations. */
pub fn without_local_session<T>(operation: impl FnOnce() -> Result<T>) -> Result<T> {
    let settings =
        Context::builder().services(Services::NONE).build().map_err(|e| e.to_string())?;
    if !enabled(&settings)?
        || !settings.read_setting(SAVE_QUEUE, true).map_err(|e| e.to_string())?
    {
        return operation();
    }
    settings.write_setting(SAVE_QUEUE, false).map_err(|e| e.to_string())?;
    let result = operation();
    settings.write_setting(SAVE_QUEUE, true).map_err(|e| e.to_string())?;
    result
}

fn save(core: &Context, enabled: bool) -> Result<()> {
    core.write_setting(MODE, enabled)
        .and_then(|_| core.settings(SettingScope::Settings)?.save())
        .map_err(|e| e.to_string())
}

fn run(core: &Context, action: &str) -> Result<()> {
    let configured = core.read_setting(PROGRAM, String::new()).map_err(|e| e.to_string())?;
    let program = if configured.is_empty() {
        crate::runtime_paths::plugins()?
            .parent()
            .map(|dir| dir.join("musikcubed"))
            .filter(|file| file.is_file())
            .unwrap_or_else(|| "musikcubed".into())
    } else {
        configured.into()
    };
    let status = Command::new(&program)
        .arg(action)
        .stdin(Stdio::null())
        .stdout(Stdio::null())
        .status()
        .map_err(|e| format!("Could not launch {}. {e}", program.display()))?;
    if !status.success() {
        return Err(format!("musikcubed {action} failed. Check the activity log."));
    }
    Ok(())
}

fn listeners(core: &Context) -> Result<Vec<&'static str>> {
    let fields = core.plugins().settings(SERVER_ID).map_err(|e| e.to_string())?;
    Ok([METADATA, AUDIO]
        .into_iter()
        .filter(|key| {
            fields
                .iter()
                .any(|field| field.key == *key && field.value == SettingValue::Boolean(true))
        })
        .collect())
}

pub fn start(core: &Context) -> Result<()> {
    let active = listeners(core)?;
    if !active.contains(&METADATA) {
        return Err("Enable the local server in Server settings before starting musikcubed.".into());
    }
    let restoring = enabled(core)?;
    let mut plugins = core.plugins();
    /* stop this process's listeners, then put the configured values back
    without applying them here. musikcubed reads them when it starts. */
    let values = |enabled| {
        active.iter().map(|&key| (key, SettingValue::Boolean(enabled))).collect::<Vec<_>>()
    };
    plugins.write_settings(SERVER_ID, &values(false)).map_err(|e| e.to_string())?;
    let stopped = plugins.apply_settings(SERVER_ID);
    plugins.write_settings(SERVER_ID, &values(true)).map_err(|e| e.to_string())?;
    let result = stopped
        .map_err(|e| e.to_string())
        .and_then(|_| save(core, true))
        .and_then(|_| run(core, "--start"));
    if result.is_err() && !restoring {
        let saved = save(core, false);
        plugins.apply_settings(SERVER_ID).map_err(|e| e.to_string())?;
        saved?;
    }
    result
}

pub fn stop(core: &Context, started: bool) -> Result<()> {
    /* a failed restore can mean musikcubed is no longer installed. */
    if started && !listeners(core)?.is_empty() {
        run(core, "--stop")?;
    }
    save(core, false)
}
