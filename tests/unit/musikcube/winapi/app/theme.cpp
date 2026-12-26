#include "app/settings/theme-settings.h"
#include "shared/theme/theme.h"
#include "shared/drawing/icon-cache.h"
#include <objbase.h>
#include <windows.h>
#include <musikcore/settings.hpp>
#include <filesystem>
#include <string>

int wmain() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        return 1;
    }

    wchar_t temp[MAX_PATH] {};

    if (!GetTempPathW(MAX_PATH, temp)) {
        return 1;
    }

    // A previous test can leave settings behind when Windows reuses a PID.
    GUID id {};
    wchar_t suffix[40] {};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, suffix, _countof(suffix))) {
        return 1;
    }
    auto directory = std::filesystem::path(temp) / (std::wstring(L"musikcube-theme-test-") + suffix);

    if (!CreateDirectoryW(directory.c_str(), nullptr)) {
        return 1;
    }

    if (!SetEnvironmentVariableW(L"APPDATA", directory.c_str())) {
        return 1;
    }

    InitializeTheme();
    using musik::core::api::Settings;
    const Settings settings(MC_SETTINGS_APPLICATION);

    if (wtl::Theme::GetMode() != wtl::Theme::Mode::System || !AcrylicEnabled() || !SetAcrylicEnabled(false)) {
        return 1;
    }

    // A fresh profile uses the left-hand buttons. Changing the theme must
    // leave the user's transport preference alone.
    if (TransportControlsFlipped() || !SetTransportControlsFlipped(true) || !TransportControlsFlipped()) {
        return 1;
    }

    if (PeakMeterColorsEnabled() || !SetPeakMeterColorsEnabled(true) || !PeakMeterColorsEnabled()) {
        return 1;
    }

    if (!SetApplicationTheme(wtl::Theme::Mode::Light)) {
        return 1;
    }

    if (wtl::Theme::GetMode() != wtl::Theme::Mode::Light || wtl::Theme::IsDark()) {
        return 1;
    }

    const COLORREF light = wtl::Theme::Current().background;

    if (!SetApplicationTheme(wtl::Theme::Mode::Dark)) {
        return 1;
    }

    if (wtl::Theme::GetMode() != wtl::Theme::Mode::Dark) {
        return 1;
    }

    HIGHCONTRASTW contrast { sizeof(contrast) };
    const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON);
    if (!highContrast && (!wtl::Theme::IsDark() || wtl::Theme::Current().background == light)) {
        return 1;
    }

    if (!highContrast) {
        const auto& palette = wtl::Theme::Current();
        if (GetRValue(palette.listHeader) < GetRValue(palette.background) + 16 ||
            GetRValue(palette.sectionHeading) <= GetRValue(palette.listHeader))
        {
            return 1;
        }
    }

    InitializeTheme();

    if (wtl::Theme::GetMode() != wtl::Theme::Mode::Dark || AcrylicEnabled() || !TransportControlsFlipped() ||
        !settings.GetBool("WtlFlipTransportControls") || !SetTransportControlsFlipped(false))
    {
        return 1;
    }

    if (!PeakMeterColorsEnabled() || !settings.GetBool("WtlPeakMeterColors") || !SetPeakMeterColorsEnabled(false)) {
        return 1;
    }

    if (!SetApplicationTheme(wtl::Theme::Mode::GruvboxDarkMedium)) {
        return 1;
    }

    if (wtl::Theme::GetMode() != wtl::Theme::Mode::GruvboxDarkMedium || TransportControlsFlipped() ||
        settings.GetBool("WtlFlipTransportControls", true))
    {
        return 1;
    }

    if (!highContrast && (!wtl::Theme::IsDark() || wtl::Theme::Current().background != RGB(40, 40, 40))) {
        return 1;
    }

    InitializeTheme();

    if (wtl::Theme::GetMode() != wtl::Theme::Mode::GruvboxDarkMedium || PeakMeterColorsEnabled() ||
        settings.GetBool("WtlPeakMeterColors", true))
    {
        return 1;
    }

    if (!SetApplicationTheme(wtl::Theme::Mode::System)) {
        return 1;
    }

    InitializeTheme();

    if (wtl::Theme::GetMode() != wtl::Theme::Mode::System) {
        return 1;
    }

    if (settings.GetInt("WtlTheme", -1) != 0) {
        return 1;
    }

    std::filesystem::remove_all(directory);
    return 0;
}
