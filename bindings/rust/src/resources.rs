use crate::{
    Context, Result,
    error::{check, owned},
    ffi,
    library::slice,
};
use std::{ffi::c_void, path::PathBuf, ptr};

/// A directory provided by the host runtime.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub enum PathKind {
    /// Application resources directory.
    Application,
    /// User home directory.
    Home,
    /// Runtime data directory; reading it may create it.
    Data,
    /// Runtime plugin directory.
    Plugins,
}

impl PathKind {
    fn raw(self) -> u32 {
        match self {
            Self::Application => ffi::MC_PATH_APPLICATION,
            Self::Home => ffi::MC_PATH_HOME,
            Self::Data => ffi::MC_PATH_DATA,
            Self::Plugins => ffi::MC_PATH_PLUGINS,
        }
    }
}

unsafe extern "C" fn one(data: *mut c_void, value: ffi::mc_string_view) {
    unsafe {
        *data.cast::<Result<String>>() = owned(value);
    }
}

unsafe extern "C" fn locale(data: *mut c_void, value: *const std::ffi::c_char) {
    unsafe { *data.cast::<Result<String>>() = crate::error::copy_c_string(value) };
}

unsafe extern "C" fn list(data: *mut c_void, value: *const std::ffi::c_char) {
    let out = unsafe { &mut *data.cast::<Result<Vec<String>>>() };
    if let Ok(values) = out {
        match unsafe { crate::error::copy_c_string(value) } {
            Ok(value) => values.push(value),
            Err(error) => *out = Err(error),
        }
    }
}

unsafe extern "C" fn visualizers(
    data: *mut c_void,
    values: *const ffi::mc_string_view,
    count: usize,
) {
    unsafe {
        *data.cast::<Result<Vec<String>>>() =
            slice(values, count).and_then(|values| values.iter().map(|v| owned(*v)).collect());
    }
}

/// Number of spectrum bins, starting at DC and excluding Nyquist.
pub const SPECTRUM_BINS: usize = ffi::MC_VISUALIZER_SPECTRUM_BINS as usize;
/// A copied FFT frame. Each value is dB above a -80 dBFS floor, clamped to
/// 0–80. Frequency spacing is sample_rate_hz / 512 Hz; Nyquist is omitted.
#[derive(Clone, Debug, PartialEq)]
pub struct Spectrum {
    /// Spectrum values, starting with DC and excluding Nyquist.
    pub bins: [f32; SPECTRUM_BINS],
    /// Sample rate used to compute this frame, in Hz.
    pub sample_rate_hz: u32,
}

/// Read translations from the host's locale resources. Not Clone or Copy.
pub struct Locale<'a> {
    context: &'a Context,
}

/// Control native visualizers and spectrum capture. Not Clone or Copy.
pub struct Visualizers<'a> {
    context: &'a Context,
}

impl Context {
    /// Read a host directory. Reading Data may create it if it does not exist.
    pub fn path(&self, kind: PathKind) -> Result<PathBuf> {
        self.ensure_running()?;

        let mut out = Ok(String::new());
        check("read path", unsafe {
            ffi::mc_path_read(kind.raw(), Some(one), ptr::from_mut(&mut out).cast())
        })?;
        out.map(PathBuf::from)
    }
    /// Access translations without changing the current language.
    pub fn locale(&self) -> Locale<'_> {
        Locale {
            context: self,
        }
    }
    /// Access visualizer controls. No window or capture is enabled yet.
    pub fn visualizers(&self) -> Visualizers<'_> {
        Visualizers {
            context: self,
        }
    }
}

impl Locale<'_> {
    /// Load resources and restore the saved language choice.
    pub fn load(&mut self, directory: &str) -> Result<()> {
        self.context.ensure_running()?;

        let directory = crate::error::c_string(directory)?;
        check("load locales", unsafe { ffi::mc_locale_load(directory.as_ptr()) })
    }
    /// List available locale names as owned strings.
    pub fn list(&self) -> Result<Vec<String>> {
        self.context.ensure_running()?;

        let mut out = Ok(Vec::new());
        check("list locales", unsafe {
            ffi::mc_locale_list(Some(list), ptr::from_mut(&mut out).cast())
        })?;
        out
    }
    /// Read the selected locale name.
    pub fn selected(&self) -> Result<String> {
        self.context.ensure_running()?;

        let mut out = Ok(String::new());
        check("read locale", unsafe {
            ffi::mc_locale_read_selected(Some(locale), ptr::from_mut(&mut out).cast())
        })?;
        out
    }
    /// Select an available locale for later translations.
    pub fn select(&mut self, locale: &str) -> Result<()> {
        self.context.ensure_running()?;

        let locale = crate::error::c_string(locale)?;
        check("select locale", unsafe { ffi::mc_locale_select(locale.as_ptr()) })
    }
    /// Translate a key. If no translation exists, the key itself is returned.
    pub fn translate(&self, key: &str) -> Result<String> {
        self.context.ensure_running()?;

        let key = crate::error::c_string(key)?;

        let mut out = Ok(String::new());
        check("translate", unsafe {
            ffi::mc_locale_translate(key.as_ptr(), Some(locale), ptr::from_mut(&mut out).cast())
        })?;
        out
    }
    /// Read a locale integer, falling back to the default locale. Missing keys
    /// return NotFound instead of substituting an arbitrary number.
    pub fn integer(&self, key: &str) -> Result<i32> {
        self.context.ensure_running()?;

        let key = crate::error::c_string(key)?;

        let mut out = 0;
        check("read locale integer", unsafe {
            ffi::mc_locale_read_integer(key.as_ptr(), &mut out)
        })?;
        Ok(out)
    }
}

impl Visualizers<'_> {
    /// List native visualizer names in display order.
    pub fn list(&self) -> Result<Vec<String>> {
        self.context.ensure_running()?;

        let mut out = Ok(Vec::new());
        check("list visualizers", unsafe {
            ffi::mc_visualizer_list(
                self.context.as_raw(),
                Some(visualizers),
                ptr::from_mut(&mut out).cast(),
            )
        })?;
        out
    }
    /// Show a visualizer by its index in list().
    pub fn show(&mut self, index: usize) -> Result<()> {
        self.context.ensure_running()?;
        check("show visualizer", unsafe { ffi::mc_visualizer_show(self.context.as_raw(), index) })
    }
    /// Hide an open native visualizer. None open returns NotFound.
    pub fn hide(&mut self) -> Result<()> {
        self.context.ensure_running()?;
        check("hide visualizer", unsafe { ffi::mc_visualizer_hide(self.context.as_raw()) })
    }
    /// Whether a native visualizer is visible.
    pub fn is_visible(&self) -> Result<bool> {
        self.context.ensure_running()?;

        let mut out = false;
        check("read visualizer visibility", unsafe {
            ffi::mc_visualizer_is_visible(self.context.as_raw(), &mut out)
        })?;
        Ok(out)
    }
    /// Enable FFT capture for the managed player. Disabled by default.
    pub fn set_spectrum_enabled(&mut self, enabled: bool) -> Result<()> {
        self.context.ensure_running()?;
        check("enable spectrum", unsafe {
            ffi::mc_visualizer_set_spectrum_enabled(self.context.as_raw(), enabled)
        })
    }
    /// Copy a complete FFT frame. NotFound means none is ready; Busy means
    /// capture changed during the copy and the caller should try again later.
    pub fn spectrum(&self) -> Result<Spectrum> {
        self.context.ensure_running()?;

        let mut out = Spectrum {
            bins: [0.0; SPECTRUM_BINS],
            sample_rate_hz: 0,
        };
        check("read spectrum", unsafe {
            ffi::mc_visualizer_read_spectrum(
                self.context.as_raw(),
                out.bins.as_mut_ptr(),
                out.bins.len(),
                &mut out.sample_rate_hz,
            )
        })?;
        Ok(out)
    }
}
