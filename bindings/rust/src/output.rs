use crate::{Context, Error, ErrorKind, Result, error::check, ffi, library::slice};
use std::{ffi::c_void, ptr};

/// How adjacent tracks transition.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum OutputTransport {
    /// Transition without a gap between tracks.
    Gapless,
    /// Overlap adjacent tracks using the configured fade.
    Crossfade,
    /// An unrecognized native value, retained for diagnostics and forward compatibility.
    Unknown(u32),
}

/// Which device to use on the selected driver.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum OutputDeviceSelection<'a> {
    /// Follow the system default device.
    SystemDefault,
    /// Select an advertised device by its nonempty ID.
    Device(&'a str),
}

/// An advertised device and its display name.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct OutputDevice {
    /// Device identifier scoped to the output driver.
    pub id: String,
    /// Human-readable display name.
    pub name: String,
}

/// An owned copy of available output drivers, devices, and current selection.
#[derive(Clone, Debug, Eq, PartialEq)]
pub struct OutputConfiguration {
    /// Available output driver names.
    pub drivers: Vec<String>,
    /// Effective driver after native fallback.
    pub selected_driver: String,
    /// Available devices for the selected driver.
    pub devices: Vec<OutputDevice>,
    /// The explicitly selected device, or `None` for the system default.
    pub selected_device: Option<OutputDevice>,
    /// How adjacent tracks transition.
    pub transport: OutputTransport,
}

unsafe fn device(value: &ffi::mc_output_device) -> Result<OutputDevice> {
    Ok(OutputDevice {
        id: unsafe { crate::error::copy_c_string(value.id)? },
        name: unsafe { crate::error::copy_c_string(value.name)? },
    })
}

unsafe extern "C" fn configuration(data: *mut c_void, value: *const ffi::mc_output_configuration) {
    let value = unsafe { &*value };
    let result = (|| unsafe {
        let selected_device = device(&value.selected_device)?;
        Ok(OutputConfiguration {
            drivers: slice(value.drivers, value.driver_count)?
                .iter()
                .map(|s| crate::error::copy_c_string(*s))
                .collect::<Result<_>>()?,
            selected_driver: crate::error::copy_c_string(value.selected_driver)?,
            devices: slice(value.devices, value.device_count)?
                .iter()
                .map(|d| device(d))
                .collect::<Result<Vec<_>>>()?
                .into_iter()
                .filter(|device| !device.id.is_empty())
                .collect(),
            selected_device: (!selected_device.id.is_empty()).then_some(selected_device),
            transport: match value.transport {
                ffi::MC_OUTPUT_GAPLESS => OutputTransport::Gapless,
                ffi::MC_OUTPUT_CROSSFADE => OutputTransport::Crossfade,
                other => OutputTransport::Unknown(other),
            },
        })
    })();
    unsafe {
        *data.cast::<Result<OutputConfiguration>>() = result;
    }
}

/// Configure process-wide audio output on the runtime thread. Not Clone or Copy.
/// URI players and the library playback service share these settings.
pub struct Output<'a> {
    context: &'a Context,
}

impl Context {
    /// Access output configuration without retaining a native handle.
    pub fn output(&self) -> Output<'_> {
        Output {
            context: self,
        }
    }
}

impl Output<'_> {
    /// Apply the current output configuration.
    pub fn reload(&self) -> Result<()> {
        self.context.ensure_running()?;
        check("reload output", unsafe { ffi::mc_output_reload(self.context.as_raw()) })
    }

    /// Read available drivers/devices and the effective fallback selection.
    pub fn configuration(&self) -> Result<OutputConfiguration> {
        self.context.ensure_running()?;

        let mut out =
            Err(Error::binding(ErrorKind::InvalidResponse, "read output", "missing inline result"));
        check("read output", unsafe {
            ffi::mc_output_read_configuration(
                self.context.as_raw(),
                Some(configuration),
                ptr::from_mut(&mut out).cast(),
            )
        })?;
        out
    }
    /// Select a driver by its advertised name. Unknown drivers return NotFound.
    pub fn select_driver(&mut self, driver: &str) -> Result<()> {
        self.context.ensure_running()?;

        let driver = crate::error::c_string(driver)?;
        check("select output driver", unsafe {
            ffi::mc_output_select_driver(self.context.as_raw(), driver.as_ptr())
        })
    }
    /// Select a device on the given driver and request a reload of local playback.
    /// If the active driver changed since it was read, returns NotFound.
    /// If the reload request fails, the new selection remains configured.
    pub fn select_device(&mut self, driver: &str, device: OutputDeviceSelection<'_>) -> Result<()> {
        self.context.ensure_running()?;

        let id = match device {
            OutputDeviceSelection::SystemDefault => "",
            OutputDeviceSelection::Device("") => {
                return Err(Error::binding(
                    ErrorKind::InvalidArgument,
                    "select output device",
                    "use SystemDefault or provide a nonempty device ID",
                ));
            }
            OutputDeviceSelection::Device(id) => id,
        };
        let driver = crate::error::c_string(driver)?;
        let id = crate::error::c_string(id)?;
        check("select output device", unsafe {
            ffi::mc_output_select_device(self.context.as_raw(), driver.as_ptr(), id.as_ptr())
        })?;
        self.reload()
    }
    /// Configure the next output reload. Unsupported combinations are rejected.
    pub fn set_transport(&mut self, transport: OutputTransport) -> Result<()> {
        self.context.ensure_running()?;

        let transport = match transport {
            OutputTransport::Gapless => ffi::MC_OUTPUT_GAPLESS,
            OutputTransport::Crossfade => ffi::MC_OUTPUT_CROSSFADE,
            OutputTransport::Unknown(_) => {
                return Err(Error::binding(
                    ErrorKind::InvalidArgument,
                    "set transport",
                    "unknown output transport",
                ));
            }
        };
        check("set output transport", unsafe { ffi::mc_output_set_transport(transport) })
    }
}
