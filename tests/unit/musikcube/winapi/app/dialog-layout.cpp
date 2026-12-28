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
        for (auto child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            wchar_t name[32] {}, text[512] {};
            GetClassNameW(child, name, std::size(name));
            const bool button = wcscmp(name, L"Button") == 0;
            if ((!button && wcscmp(name, L"Static") != 0) || !GetWindowTextW(child, text, std::size(text))) {
                continue;
            }

            RECT box {};
            GetClientRect(child, &box);
            const auto style = GetWindowLongPtrW(child, GWL_STYLE) & BS_TYPEMASK;
            const bool check = button && style == BS_AUTOCHECKBOX;
            const int needed = check || (button && (resource == IDD_URI || resource == IDD_FOLDERS))
                ? wtl::ButtonWidth(child)
                : wtl::CaptionWidth(child);
            if (needed > box.right || wcsstr(text, L"_TSTR_")) {
                fprintf(stderr, "%s dialog %d control %d needs %d px in %ld px\n", locale.c_str(), resource,
                    GetDlgCtrlID(child), needed, box.right);
                assert(false);
            }
        }
    }

    void CheckDialog(int resource, const std::string& locale) {
        auto dialog = CreateDialogW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resource), nullptr, nullptr);
        assert(dialog);
        LocalizeDialog(dialog);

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
        else if (resource == IDD_FOLDERS) {
            DialogLayout::Folders(dialog);
            assert(Bounds(dialog, IDC_STOP_SCAN).right < Bounds(dialog, IDOK).left);
            assert(Bounds(dialog, IDOK).right == Bounds(dialog, IDC_FOLDER_LIST).right);
        }
        else if (resource == IDD_URI) {
            DialogLayout::Uri(dialog);
            assert(Bounds(dialog, IDC_URI_STOP).right < Bounds(dialog, IDC_URI_STATUS).left);
        }
        CheckCaptions(dialog, resource, locale);

        if (resource == IDD_SMART_PLAYLIST) {
            const auto stale = Localize(L"smart_stale");
            for (const auto& message : { stale, stale + L"\n" + stale }) {
                DialogLayout::Message(dialog, message);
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
                 IDD_NAME, IDD_FOLDERS, IDD_APPEARANCE, IDD_PLUGINS })
        {
            CheckDialog(resource, locale);
        }
    }
    std::filesystem::remove_all(directory);
}
