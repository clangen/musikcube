mod advanced;
use crate::musikcore::Result;
pub use advanced::{advanced_settings, apply_advanced};

pub const SERVER_ID: &str = "9fc897a3-dfd5-4524-a0fc-b02f46aea4a9";

#[derive(Clone)]
pub struct Device {
    pub id: String,
    pub name: String,
}
#[derive(Clone)]
pub struct Output {
    pub drivers: Vec<String>,
    pub driver: String,
    pub devices: Vec<Device>,
    pub device: Option<String>,
    pub transport: ::musikcore::OutputTransport,
}
impl Output {
    pub fn read(musikcore: &::musikcore::Context) -> Result<Self> {
        let output = musikcore.output().configuration().map_err(|e| e.to_string())?;
        let devices = output
            .devices
            .into_iter()
            .map(|device| Device {
                id: device.id,
                name: device.name,
            })
            .collect();
        Ok(Self {
            drivers: output.drivers,
            driver: output.selected_driver,
            device: output.selected_device.map(|device| device.id),
            devices,
            transport: output.transport,
        })
    }
}
pub use ::musikcore::{PluginInfo as Plugin, SettingValue as Value};

pub fn plugins(musikcore: &::musikcore::Context) -> Result<Vec<Plugin>> {
    let plugins = musikcore.plugins().list().map_err(|e| e.to_string())?;
    #[cfg(unix)]
    if crate::daemon::enabled(musikcore)? {
        return Ok(plugins.into_iter().filter(|plugin| plugin.id != SERVER_ID).collect());
    }
    Ok(plugins)
}

#[derive(Clone)]
pub struct Setting {
    pub key: String,
    pub label: String,
    pub enabled_by: Option<String>,
    pub masked: bool,
    pub value: Value,
    pub applied: Value,
    pub minimum: f64,
    pub maximum: f64,
    pub number: String,
    pub choices: Vec<String>,
    pub allow_empty: bool,
}
impl From<::musikcore::PluginSetting> for Setting {
    fn from(field: ::musikcore::PluginSetting) -> Self {
        Self {
            label: field.key.replace('_', " "),
            masked: field.key == "password",
            enabled_by: None,
            key: field.key,
            applied: field.value.clone(),
            number: match field.value {
                Value::Number(n) => n.to_string(),
                Value::Integer(n) => n.to_string(),
                _ => String::new(),
            },
            value: field.value,
            minimum: field.minimum,
            maximum: field.maximum,
            choices: field.choices,
            allow_empty: field.allow_empty,
        }
    }
}
impl Setting {
    fn validate(&mut self) -> Result<()> {
        if let Value::Text(text) = &self.value
            && text.is_empty()
            && !self.allow_empty
        {
            return Err(format!("{} requires a value.", self.label));
        }
        self.value = self.parsed_value(&self.label)?;
        Ok(())
    }

    /* keep unfinished edits (including an empty field) until Apply. */
    pub fn parsed_value(&self, label: &str) -> Result<Value> {
        let text = self.number.trim();
        let valid = |n: f64| (self.minimum..=self.maximum).contains(&n) && n.is_finite();
        Ok(match self.value {
            Value::Integer(_) => Value::Integer(
                text.parse::<i32>().ok().filter(|&n| valid(n.into())).ok_or_else(|| {
                    format!(
                        "{label} must be a whole number from {} to {}.",
                        self.minimum, self.maximum
                    )
                })?,
            ),
            Value::Number(_) => {
                Value::Number(text.parse::<f64>().ok().filter(|&n| valid(n)).ok_or_else(|| {
                    format!("{label} must be between {} and {}.", self.minimum, self.maximum)
                })?)
            }
            _ => self.value.clone(),
        })
    }
}
pub fn plugin_settings(musikcore: &::musikcore::Context, id: &str) -> Result<Vec<Setting>> {
    if id.is_empty() {
        return Ok(Vec::new());
    }
    match musikcore.plugins().settings(id) {
        Ok(values) => Ok(values.into_iter().map(Setting::from).collect()),
        Err(error) if error.kind == ::musikcore::ErrorKind::Unsupported => Ok(Vec::new()),
        Err(error) => Err(error.to_string()),
    }
}
pub fn apply_plugin(
    musikcore: &::musikcore::Context,
    plugin: &mut Plugin,
    settings: &mut [Setting],
    enabled: bool,
) -> Result<()> {
    for setting in settings.iter_mut() {
        setting.validate()?;
    }
    for setting in settings {
        if setting.applied != setting.value {
            musikcore
                .plugins()
                .write_setting(&plugin.id, &setting.key, setting.value.clone())
                .map_err(|e| e.to_string())?;
            setting.applied = setting.value.clone();
        }
    }
    if plugin.enabled != enabled {
        musikcore.plugins().set_enabled(&plugin.filename, enabled).map_err(|e| e.to_string())?;
        plugin.enabled = enabled;
    }
    Ok(())
}
