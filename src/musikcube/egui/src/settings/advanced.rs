use super::{Result, Setting, Value};
use ::musikcore::{Context, PluginSetting, SettingScope};

fn schema(read: impl Fn(&str, Value) -> Result<Value>) -> Result<Vec<Setting>> {
    let field = |key: &str, label: &str, default, minimum, maximum| -> Result<Setting> {
        let mut field = Setting::from(PluginSetting {
            key: key.into(),
            value: read(key, default)?,
            minimum,
            maximum,
            precision: 0,
            choices: Vec::new(),
            allow_empty: true,
        });
        field.label = label.into();
        Ok(field)
    };
    let toggle = |key, label, default| field(key, label, Value::Boolean(default), 0., 0.);
    let integer =
        |key, label, default, max: i32| field(key, label, Value::Integer(default), 1., max.into());

    let threads = if cfg!(target_arch = "arm") {
        2
    } else {
        4
    };
    let mut resume = toggle("ResumePlaybackOnStartup", "Resume playback on startup", false)?;
    resume.enabled_by = Some("SaveSessionOnExit".into());
    let mut token =
        field("AuddioApiToken", "AudD API token for lyrics", Value::Text(String::new()), 0., 0.)?;
    token.masked = true;

    Ok(vec![
        toggle("SaveSessionOnExit", "Save and restore the playback queue", true)?,
        resume,
        integer("CrossfadeDurationMs", "Crossfade duration (ms)", 1500, 65535)?,
        integer("PlaybackTrackQueryTimeoutMs", "Track lookup timeout (ms)", 30000, i32::MAX)?,
        integer("IndexerThreadCount", "Scanner threads", threads, 32)?,
        integer("IndexerTransactionInterval", "Files per database update", 300, 1024)?,
        toggle("RemoveMissingFiles", "Remove missing files from the library", true)?,
        toggle("IndexerLogEnabled", "Write a scan log", false)?,
        token,
    ])
}

pub fn advanced_settings(context: &Context) -> Result<Vec<Setting>> {
    let store = context.settings(SettingScope::Settings).map_err(|e| e.to_string())?;
    schema(|key, default| store.read_custom(key, default).map_err(|e| e.to_string()))
}

pub fn apply_advanced(context: &Context, fields: &mut [Setting]) -> Result<()> {
    let mut changes = Vec::new();
    let mut previous = Vec::new();
    for field in fields {
        field.validate()?;
        if field.value != field.applied {
            changes.push((field.key.as_str(), field.value.clone()));
            previous.push((field.key.as_str(), field.applied.clone()));
        }
    }
    if !changes.is_empty() {
        let mut store = context.settings(SettingScope::Settings).map_err(|e| e.to_string())?;
        store.write_custom(&changes).map_err(|e| e.to_string())?;
        if let Err(error) = store.save() {
            store.write_custom(&previous).map_err(|e| e.to_string())?;
            return Err(format!("Could not save advanced settings. {error}"));
        }
    }
    Ok(())
}

#[test]
fn advanced_defaults_and_dependencies_are_valid() {
    let mut fields = schema(|_, value| Ok(value)).unwrap();
    let mut seen = std::collections::HashMap::new();
    for field in &mut fields {
        field.validate().unwrap();
        if let Some(parent) = &field.enabled_by {
            assert_eq!(seen.get(parent), Some(&true), "Expected an earlier checkbox");
        }
        assert!(seen.insert(field.key.clone(), matches!(field.value, Value::Boolean(_))).is_none());
    }
    assert!(fields.iter().any(|f| f.key == "AuddioApiToken" && f.masked && f.allow_empty));
}
