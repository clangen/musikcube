#pragma once
#include "shared/theme/theme.h"

// The player owns theme selection and persistence. Rendering also works without a settings store.
void InitializeTheme();
bool SetApplicationTheme(wtl::Theme::Mode mode);
bool AcrylicEnabled();
bool SetAcrylicEnabled(bool enabled);
bool TransportControlsFlipped();
bool SetTransportControlsFlipped(bool enabled);
bool PeakMeterColorsEnabled();
bool SetPeakMeterColorsEnabled(bool enabled);
