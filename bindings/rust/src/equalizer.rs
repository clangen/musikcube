use crate::{Context, Result, error::check, ffi};
/// Number of equalizer bands in the native engine.
pub const EQUALIZER_BAND_COUNT: usize = ffi::MC_EQUALIZER_BAND_COUNT as usize;
/// One equalizer band, expressed in Hz and decibels.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct EqualizerBand {
    /// Center frequency in Hz.
    pub frequency_hz: u32,
    /// Gain adjustment in decibels.
    pub gain_db: f64,
}

/// An owned snapshot of the equalizer's enabled state and frequency bands.
#[derive(Clone, Debug, PartialEq)]
pub struct EqualizerState {
    /// Whether processing or this plugin is enabled.
    pub enabled: bool,
    /// Bands in ascending frequency order.
    pub bands: [EqualizerBand; EQUALIZER_BAND_COUNT],
}

/// Access the runtime's equalizer. Not Clone or Copy. The native plugin may be
/// unavailable; Unsupported is preserved so a UI can hide these controls.
pub struct Equalizer<'a> {
    context: &'a Context,
}

impl Context {
    /// Access equalizer controls. This does not enable the equalizer.
    pub fn equalizer(&self) -> Equalizer<'_> {
        Equalizer {
            context: self,
        }
    }
}

impl Equalizer<'_> {
    /// Read center frequencies and gains in ascending frequency order.
    pub fn state(&self) -> Result<EqualizerState> {
        self.context.ensure_running()?;

        let mut state = ffi::mc_equalizer_state::default();
        check("read equalizer", unsafe {
            ffi::mc_equalizer_get_state(self.context.as_raw(), &mut state)
        })?;
        Ok(EqualizerState {
            enabled: state.enabled,
            bands: state.bands.map(|b| EqualizerBand {
                frequency_hz: b.frequency,
                gain_db: b.gain,
            }),
        })
    }
    /// Enable or bypass processing, retaining the current gains.
    pub fn set_enabled(&mut self, enabled: bool) -> Result<()> {
        self.context.ensure_running()?;
        check("enable equalizer", unsafe {
            ffi::mc_equalizer_set_enabled(self.context.as_raw(), enabled)
        })
    }
    /// Set all gains in dB. Values must be finite and between -20 and +20.
    /// The fixed array prevents accidentally passing the wrong number of bands.
    pub fn set_gains(&mut self, gains: &[f64; EQUALIZER_BAND_COUNT]) -> Result<()> {
        self.context.ensure_running()?;
        check("set equalizer gains", unsafe {
            ffi::mc_equalizer_set_gains(self.context.as_raw(), gains.as_ptr(), gains.len())
        })
    }
}
