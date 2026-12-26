#include "theme-settings.h"
#include <musikcore/settings.hpp>

namespace {
    constexpr auto ThemeKey = "WtlTheme";
    constexpr auto AcrylicKey = "WtlAcrylic";
    constexpr auto FlipTransportControlsKey = "WtlFlipTransportControls";
    constexpr auto PeakMeterColorsKey = "WtlPeakMeterColors";
    bool acrylicEnabled = true;
    bool transportControlsFlipped = false;
    bool peakMeterColorsEnabled = false;
    namespace api = musik::core::api;

    bool SaveAppearance(const mc_setting_entry& setting) {
        try {
            api::Settings settings(MC_SETTINGS_APPLICATION);
            settings.Write({ setting });
            return settings.Save() == MC_OK;
        }
        catch (const api::Error&) {
            return false;
        }
    }
}

void InitializeTheme() {
    std::filesystem::path directory;
    wchar_t executable[32768];
    const DWORD length = GetModuleFileNameW(nullptr, executable, _countof(executable));

    if (length && length < _countof(executable)) {
        directory = std::filesystem::path(executable).parent_path() / L"resources/wtl/themes";
    }

    int saved = 0;

    try {
        const api::Settings settings(MC_SETTINGS_APPLICATION);
        saved = settings.GetInt(ThemeKey, 0);
        acrylicEnabled = settings.GetBool(AcrylicKey, true);
        transportControlsFlipped = settings.GetBool(FlipTransportControlsKey, false);
        peakMeterColorsEnabled = settings.GetBool(PeakMeterColorsKey, false);
    }
    catch (const api::Error&) {
        // Use the system theme if the settings store is unavailable.
    }

    using wtl::Theme::Mode;
    const auto mode = saved >= static_cast<int>(Mode::System) && saved <= static_cast<int>(Mode::GruvboxDarkMedium)
        ? static_cast<Mode>(saved)
        : Mode::System;
    using wtl::Theme::Palette;

    // Preserve existing player theme files, including names used by AppKit.
    wtl::Theme::Initialize(mode, directory,
        {
            { L"playing", &Palette::activeRow },
            { L"playingText", &Palette::activeRowText },
            { L"spectrumBackground", &Palette::graphBackground },
            { L"categoryHeading", &Palette::sectionHeading },
            { L"categoryFilterText", &Palette::filterText },
        });
}

bool SetApplicationTheme(wtl::Theme::Mode value) {
    wtl::Theme::SetMode(value);

    return SaveAppearance(api::Setting(ThemeKey, static_cast<int32_t>(value)));
}

bool AcrylicEnabled() {
    return acrylicEnabled;
}

bool SetAcrylicEnabled(bool enabled) {
    acrylicEnabled = enabled;
    return SaveAppearance(api::Setting(AcrylicKey, enabled));
}

bool TransportControlsFlipped() {
    return transportControlsFlipped;
}

bool SetTransportControlsFlipped(bool enabled) {
    transportControlsFlipped = enabled;
    return SaveAppearance(api::Setting(FlipTransportControlsKey, enabled));
}

bool PeakMeterColorsEnabled() {
    return peakMeterColorsEnabled;
}

bool SetPeakMeterColorsEnabled(bool enabled) {
    peakMeterColorsEnabled = enabled;
    return SaveAppearance(api::Setting(PeakMeterColorsKey, enabled));
}
