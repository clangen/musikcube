use crate::{
    Context, Result, SettingValue,
    error::{check, owned},
    ffi,
    library::slice,
};
use std::{ffi::c_void, ptr};
/// Information about an installed plugin. Skipped binaries have empty id, name and version.
/// Use the filename to re-enable one for the next session.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct PluginInfo {
    /// Plugin identifier. Empty for skipped binaries.
    pub id: String,
    /// Human-readable display name.
    pub name: String,
    /// Version declared by the plugin.
    pub version: String,
    /// Plugin binary filename inside the plugin directory.
    pub filename: String,
    /// Whether processing or this plugin is enabled.
    pub enabled: bool,
}

/// One plugin setting, with its current value and editing constraints.
#[derive(Clone, Debug, PartialEq)]
pub struct PluginSetting {
    /// Metadata or setting key.
    pub key: String,
    /// Current value, using the declared type.
    pub value: SettingValue,
    /// Inclusive lower numeric limit.
    pub minimum: f64,
    /// Inclusive upper numeric limit.
    pub maximum: f64,
    /// Decimal places recommended for numeric editors.
    pub precision: i32,
    /// Allowed text values; empty means unrestricted.
    pub choices: Vec<String>,
    /// Whether an unrestricted text value may be empty.
    pub allow_empty: bool,
}

unsafe extern "C" fn plugin(data: *mut c_void, value: *const ffi::mc_plugin_info) {
    let out = unsafe { &mut *data.cast::<Result<Vec<PluginInfo>>>() };
    if let Ok(rows) = out {
        let value = unsafe { &*value };
        let row = (|| unsafe {
            Ok(PluginInfo {
                id: crate::error::copy_c_string(value.id)?,
                name: crate::error::copy_c_string(value.name)?,
                version: crate::error::copy_c_string(value.version)?,
                filename: crate::error::copy_c_string(value.filename)?,
                enabled: value.enabled,
            })
        })();
        match row {
            Ok(row) => rows.push(row),
            Err(error) => *out = Err(error),
        }
    }
}

unsafe extern "C" fn setting(data: *mut c_void, value: *const ffi::mc_plugin_setting) {
    let out = unsafe { &mut *data.cast::<Result<Vec<PluginSetting>>>() };
    if let Ok(rows) = out {
        let value = unsafe { &*value };
        let row = (|| unsafe {
            Ok(PluginSetting {
                key: crate::error::copy_c_string(value.key)?,
                value: SettingValue::from_raw(&value.value)?,
                minimum: value.minimum,
                maximum: value.maximum,
                precision: value.precision,
                choices: slice(value.choices, value.choice_count)?
                    .iter()
                    .map(|s| owned(*s))
                    .collect::<Result<_>>()?,
                allow_empty: value.allow_empty,
            })
        })();
        match row {
            Ok(row) => rows.push(row),
            Err(error) => *out = Err(error),
        }
    }
}

/// Inspect installed plugins and their settings. Not Clone or Copy. This is
/// consumer access to existing plugins, not an API for implementing providers.
pub struct Plugins<'a> {
    context: &'a Context,
}

impl Context {
    /// Access installed plugin information on this runtime's thread.
    pub fn plugins(&self) -> Plugins<'_> {
        Plugins {
            context: self,
        }
    }
}

impl Plugins<'_> {
    /// List plugins with owned strings that remain valid after this call.
    pub fn list(&self) -> Result<Vec<PluginInfo>> {
        self.context.ensure_running()?;

        let mut out = Ok(Vec::new());
        check("list plugins", unsafe {
            ffi::mc_plugins_list(
                self.context.as_raw(),
                Some(plugin),
                ptr::from_mut(&mut out).cast(),
            )
        })?;
        out
    }
    /// Persist whether a plugin binary is enabled. Existing instances stay alive.
    pub fn set_enabled(&mut self, filename: &str, enabled: bool) -> Result<()> {
        self.context.ensure_running()?;

        let filename = crate::error::c_string(filename)?;
        check("enable plugin", unsafe {
            ffi::mc_plugin_set_enabled(self.context.as_raw(), filename.as_ptr(), enabled)
        })
    }
    /// Read exposed settings by plugin ID. No schema returns Unsupported.
    pub fn settings(&self, id: &str) -> Result<Vec<PluginSetting>> {
        self.context.ensure_running()?;

        let id = crate::error::c_string(id)?;

        let mut out = Ok(Vec::new());
        check("read plugin settings", unsafe {
            ffi::mc_plugin_read_settings(
                self.context.as_raw(),
                id.as_ptr(),
                Some(setting),
                ptr::from_mut(&mut out).cast(),
            )
        })?;
        out
    }
    /// Validate and persist one setting using the plugin's declared schema.
    pub fn write_setting(&mut self, id: &str, key: &str, value: SettingValue) -> Result<()> {
        self.context.ensure_running()?;

        let id = crate::error::c_string(id)?;

        let key = crate::error::c_string(key)?;
        let entry = ffi::mc_setting_entry {
            key: key.as_ptr(),
            value: value.raw()?,
        };
        check("write plugin setting", unsafe {
            ffi::mc_plugin_write_setting(self.context.as_raw(), id.as_ptr(), &entry)
        })
    }

    /// Validate and save several settings together. No values are saved if validation fails.
    pub fn write_settings(&mut self, id: &str, settings: &[(&str, SettingValue)]) -> Result<()> {
        self.context.ensure_running()?;

        let id = crate::error::c_string(id)?;
        let keys = settings
            .iter()
            .map(|(key, _)| crate::error::c_string(key))
            .collect::<Result<Vec<_>>>()?;
        let entries = settings
            .iter()
            .zip(&keys)
            .map(|((_, value), key)| {
                Ok(ffi::mc_setting_entry {
                    key: key.as_ptr(),
                    value: value.raw()?,
                })
            })
            .collect::<Result<Vec<_>>>()?;
        check("write plugin settings", unsafe {
            ffi::mc_plugin_write_settings(
                self.context.as_raw(),
                id.as_ptr(),
                entries.as_ptr(),
                entries.len(),
            )
        })
    }

    /// Restart a running plugin integration to apply its saved settings.
    pub fn apply_settings(&mut self, id: &str) -> Result<()> {
        self.context.ensure_running()?;

        let id = crate::error::c_string(id)?;
        check("apply plugin settings", unsafe {
            ffi::mc_plugin_apply_settings(self.context.as_raw(), id.as_ptr())
        })
    }
}
