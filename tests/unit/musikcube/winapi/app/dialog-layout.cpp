#include "app/dialogs/dialog-layout.h"
#include "app/settings/localization.h"
#include "resources/resources.h"
#include "shared/layout/linear-layout.h"
#include "shared/layout/measure.h"
#include <commctrl.h>
#include <objbase.h>
#include <filesystem>
#include <musikcore/locale.hpp>
#undef NDEBUG
#include <cassert>

namespace {
    RECT Bounds(HWND dialog, int id) {
        RECT rect {};
        assert(GetWindowRect(GetDlgItem(dialog, id), &rect));
        return rect;
    }

    void AddChoice(HWND dialog, int id, const std::wstring& text) {
        assert(SendDlgItemMessageW(dialog, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str())) >= 0);
    }

    void CheckCaptions(HWND dialog, int resource, const std::string& locale) {
        RECT client {};
        GetClientRect(dialog, &client);
        MapWindowPoints(dialog, nullptr, reinterpret_cast<POINT*>(&client), 2);
        for (auto child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            wchar_t name[32] {}, text[512] {};
            GetClassNameW(child, name, std::size(name));
            const bool button = wcscmp(name, L"Button") == 0;
            if ((!button && wcscmp(name, L"Static") != 0) || !GetWindowTextW(child, text, std::size(text))) {
                continue;
            }

            RECT box {};
            assert(GetWindowRect(child, &box));
            assert(box.left >= client.left && box.right <= client.right);
            assert(box.top >= client.top && box.bottom <= client.bottom);
            GetClientRect(child, &box);
            const int needed = button ? wtl::ButtonWidth(child) : wtl::CaptionWidth(child);
            if (needed > box.right || wcsstr(text, L"_TSTR_")) {
                fprintf(stderr, "%s dialog %d control %d needs %d px in %ld px\n", locale.c_str(), resource,
                    GetDlgCtrlID(child), needed, box.right);
                assert(false);
            }
        }
    }

    void CheckDialog(int resource, const std::string& locale, int stretch = 0) {
        auto dialog = CreateDialogW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resource), nullptr, nullptr);
        assert(dialog);
        LocalizeDialog(dialog);
        if (stretch) {
            SetDlgItemTextW(dialog, stretch, std::wstring(42, L'W').c_str());
        }

        if (resource == IDD_AUDIO) {
            for (auto key : { L"gapless", L"crossfade" }) {
                AddChoice(dialog, IDC_TRANSPORT, Localize(key));
            }
            for (auto key : { L"off", L"track", L"album" }) {
                AddChoice(dialog, IDC_REPLAY_GAIN, Localize(key));
            }
            DialogLayout::Audio(dialog);
            assert(Bounds(dialog, IDC_PREAMP_LABEL).right < Bounds(dialog, IDC_PREAMP).left);
            assert(Bounds(dialog, IDC_SET_PREAMP).right < Bounds(dialog, IDC_ENABLE).left);
            const auto mode = Bounds(dialog, IDC_TRANSPORT);
            const auto gain = Bounds(dialog, IDC_GAIN_MODE_LABEL);
            assert(mode.right < gain.left || mode.bottom <= gain.top);
            assert(Bounds(dialog, IDC_REPLAY_GAIN).bottom <= Bounds(dialog, IDC_PREAMP).top);
        }
        else if (resource == IDD_EQUALIZER) {
            /* the open list can be much wider than the closed combo. */
            AddChoice(dialog, IDC_EQ_PRESET, std::wstring(80, L'W'));
            DialogLayout::Equalizer(dialog);
            auto preset = Bounds(dialog, IDC_EQ_PRESET);
            assert(Bounds(dialog, IDC_ENABLE).right < preset.left && preset.left < preset.right);
            assert(preset.right < Bounds(dialog, IDC_EQ_RESET).left);
            assert(SendDlgItemMessageW(dialog, IDC_EQ_PRESET, CB_GETDROPPEDWIDTH, 0, 0) > preset.right - preset.left);
        }
        else if (resource == IDD_LOCAL_LIBRARIES) {
            DialogLayout::LocalLibraries(dialog);
            assert(Bounds(dialog, IDC_LIBRARY_LIST).right < Bounds(dialog, IDC_NAME_LABEL).left);
            assert(Bounds(dialog, IDC_NAME_LABEL).right < Bounds(dialog, IDC_NAME).left);
            assert(Bounds(dialog, IDC_LIBRARY_NEW).right < Bounds(dialog, IDC_LIBRARY_OPEN).left);
            assert(Bounds(dialog, IDC_LIBRARY_OPEN).right < Bounds(dialog, IDC_LIBRARY_REMOVE).left);
            assert(Bounds(dialog, IDC_LIBRARY_REMOVE).right < Bounds(dialog, IDC_REMOVE_MISSING).left);
            assert(Bounds(dialog, IDC_ADD_FOLDER).right < Bounds(dialog, IDC_REMOVE_FOLDER).left);
            assert(Bounds(dialog, IDC_REMOVE_FOLDER).bottom < Bounds(dialog, IDC_SCAN_STARTUP).top);
            assert(Bounds(dialog, IDC_MESSAGE).right < Bounds(dialog, IDCANCEL).left);
            assert(Bounds(dialog, IDCANCEL).right < Bounds(dialog, IDOK).left);
            assert(Bounds(dialog, IDOK).right == Bounds(dialog, IDC_FOLDER_LIST).right);
        }
        else if (resource == IDD_URI) {
            DialogLayout::Uri(dialog);
            const auto status = Bounds(dialog, IDC_URI_STATUS);
            for (auto state : DialogLayout::UriStates) {
                assert(wtl::TextMetrics(GetDlgItem(dialog, IDC_URI_STATUS)).Width(state) <= status.right - status.left);
            }
            assert(Bounds(dialog, IDC_URI_STOP).right < Bounds(dialog, IDC_URI_STATUS).left);
        }
        else if (resource == IDD_APPEARANCE) {
            for (auto key : { L"use_windows_setting", L"light", L"dark", L"gruvbox_dark_medium" }) {
                AddChoice(dialog, IDC_THEME, Localize(key));
            }
            DialogLayout::Appearance(dialog);
            assert(Bounds(dialog, IDC_THEME_LABEL).right < Bounds(dialog, IDC_THEME).left);
        }
        else if (resource == IDD_NAME) {
            DialogLayout::Name(dialog);
            assert(Bounds(dialog, IDOK).right < Bounds(dialog, IDCANCEL).left);
        }
        else if (resource == IDD_SERVER_SETTINGS) {
            DialogLayout::ServerSettings(dialog);
            assert(Bounds(dialog, IDC_TRANSCODE_LABEL).right < Bounds(dialog, IDC_TRANSCODE_LIMIT).left);
            assert(Bounds(dialog, IDCANCEL).right < Bounds(dialog, IDOK).left);
        }
        else if (resource == IDD_SERVER) {
            for (auto key : { L"stream_original", L"stream_unrecognized", L"stream_transcode" }) {
                AddChoice(dialog, IDC_STREAMING_MODE, Localize(key));
            }
            AddChoice(dialog, IDC_STREAMING_ENCODER, Localize(L"flac_lossless"));
            AddChoice(dialog, IDC_STREAMING_BITRATE, L"320 kbps");
            DialogLayout::Connections(dialog);
            assert(Bounds(dialog, IDC_SERVER_MESSAGE).right < Bounds(dialog, IDCANCEL).left);
            assert(Bounds(dialog, IDCANCEL).right < Bounds(dialog, IDOK).left);
            assert(Bounds(dialog, IDC_METADATA_PORT).right < Bounds(dialog, IDC_AUDIO_PORT_LABEL).left);
            assert(Bounds(dialog, IDC_AUDIO_PORT_LABEL).right < Bounds(dialog, IDC_AUDIO_PORT).left);
            assert(Bounds(dialog, IDC_STREAMING_ENCODER).right < Bounds(dialog, IDC_STREAMING_BITRATE).left);
        }
        else if (resource == IDD_SMART_PLAYLIST) {
            const auto refresh = stretch == IDC_LIMIT ? std::wstring(30, L'W') : Localize(L"smart_refresh");
            DialogLayout::SmartPlaylist(dialog, refresh);
            const auto reload = Bounds(dialog, IDC_RELOAD);
            assert(reload.right - reload.left >= wtl::ButtonWidth(GetDlgItem(dialog, IDC_RELOAD), refresh));
            assert(reload.right < Bounds(dialog, IDOK).left);
            assert(Bounds(dialog, IDOK).right < Bounds(dialog, IDCANCEL).left);
        }
        for (int id : { IDC_THEME, IDC_STREAMING_MODE, IDC_STREAMING_ENCODER, IDC_STREAMING_BITRATE }) {
            if (const auto combo = GetDlgItem(dialog, id)) {
                const auto area = Bounds(dialog, id);
                assert(area.right - area.left >= wtl::FitComboDropDown(combo));
            }
        }
        CheckCaptions(dialog, resource, locale);

        if (resource == IDD_SMART_PLAYLIST) {
            const auto stale = Localize(L"smart_stale");
            for (const auto& message : { stale, stale + L"\n" + stale }) {
                DialogLayout::Message(dialog, message, IDC_MESSAGE);
                const auto area = Bounds(dialog, IDC_MESSAGE);
                using Box = wtl::LinearLayout;
                auto label = Box::Text(GetDlgItem(dialog, IDC_MESSAGE), Box::TextFlow::Wrap);
                assert(label.Measure(area.right - area.left).cy <= area.bottom - area.top);
                assert(area.right < Bounds(dialog, IDC_RELOAD).left);
            }
        }
        DestroyWindow(dialog);
    }
}

int main() {
    namespace api = musik::core::api;
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_WIN95_CLASSES };
    assert(InitCommonControlsEx(&controls));

    GUID id {};
    wchar_t suffix[40] {};
    assert(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, suffix, std::size(suffix)));
    const auto directory = std::filesystem::temp_directory_path() / (std::wstring(L"musikcube-layout-") + suffix);
    assert(std::filesystem::create_directory(directory));
    assert(SetEnvironmentVariableW(L"APPDATA", directory.c_str()));
    assert(api::LoadLocales(WINAPI_LOCALES) == MC_OK);
    const auto locales = api::ReadLocales();
    assert(!locales.empty());
    for (const auto& locale : locales) {
        assert(api::SelectLocale(locale) == MC_OK);
        for (auto resource : { IDD_AUDIO, IDD_SERVER, IDD_SERVER_SETTINGS, IDD_EQUALIZER, IDD_SMART_PLAYLIST, IDD_URI,
                 IDD_NAME, IDD_LOCAL_LIBRARIES, IDD_APPEARANCE, IDD_PLUGINS })
        {
            CheckDialog(resource, locale);
        }
    }
    CheckDialog(IDD_APPEARANCE, "long", IDC_ACRYLIC);
    CheckDialog(IDD_SERVER_SETTINGS, "long", IDC_ALLOW_INCOMING);
    CheckDialog(IDD_SERVER, "long", IDCANCEL);
    CheckDialog(IDD_SERVER, "long", IDC_AUDIO_PORT_LABEL);
    CheckDialog(IDD_SERVER_SETTINGS, "long", IDC_TRANSCODE_LABEL);
    CheckDialog(IDD_SMART_PLAYLIST, "long", IDC_RELOAD);
    CheckDialog(IDD_SMART_PLAYLIST, "long", IDC_LIMIT);
    CheckDialog(IDD_EQUALIZER, "long", IDC_ENABLE);
    CheckDialog(IDD_NAME, "long", IDOK);
    CheckDialog(IDD_LOCAL_LIBRARIES, "long", IDC_LIBRARY_OPEN);
    CheckDialog(IDD_LOCAL_LIBRARIES, "long", IDC_REMOVE_MISSING);
    CheckDialog(IDD_LOCAL_LIBRARIES, "long", IDC_NAME_LABEL);
    CheckDialog(IDD_LOCAL_LIBRARIES, "long", IDCANCEL);
    CheckDialog(IDD_SERVER, "long", IDC_LIBRARY_LIST_LABEL);
    std::filesystem::remove_all(directory);
}
