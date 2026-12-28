#include "app/dialogs/dialog-layout.h"
#include "app/main-window.h"
#include "app/settings/theme-settings.h"
#include <iterator>

namespace {
    using Mode = wtl::Theme::Mode;
    constexpr struct ThemeChoice {
        Mode mode;
        const wchar_t* label;
    } themes[] { { Mode::System, L"use_windows_setting" }, { Mode::Light, L"light" }, { Mode::Dark, L"dark" },
        { Mode::GruvboxDarkMedium, L"gruvbox_dark_medium" } };

    void Style(HWND dialog) {
        wtl::Theme::ApplyCaption(dialog);
        RedrawWindow(dialog, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }
}

LRESULT MainWindow::OnAppearance(WORD, WORD, HWND, BOOL&) {
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_APPEARANCE), this->m_hWnd, AppearanceProc,
        reinterpret_cast<LPARAM>(this));
    return 0;
}

INT_PTR CALLBACK MainWindow::AppearanceProc(HWND dialog, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
        ::SetWindowLongPtrW(dialog, DWLP_USER, l);
    }
    auto* player = reinterpret_cast<MainWindow*>(::GetWindowLongPtrW(dialog, DWLP_USER));
    if (!player) {
        return FALSE;
    }

    if (msg == WM_INITDIALOG) {
        LocalizeDialog(dialog);
        for (const auto& theme : themes) {
            auto index = ::SendDlgItemMessageW(
                dialog, IDC_THEME, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(Localize(theme.label).c_str()));
            if (theme.mode == wtl::Theme::GetMode()) {
                ::SendDlgItemMessageW(dialog, IDC_THEME, CB_SETCURSEL, index, 0);
            }
        }

        ::EnableWindow(::GetDlgItem(dialog, IDC_ACRYLIC), player->frame.AcrylicAvailable());
        ::CheckDlgButton(dialog, IDC_ACRYLIC, player->frame.AcrylicActive());
        ::CheckDlgButton(dialog, IDC_CLOSE_TO_TRAY, player->tray.CloseToTray());
        ::CheckDlgButton(dialog, IDC_FLIP_TRANSPORT, TransportControlsFlipped());
        ::CheckDlgButton(dialog, IDC_METER_COLORS, PeakMeterColorsEnabled());
        Style(dialog);
        DialogLayout::Appearance(dialog);
        wtl::CenterDialog(dialog);
        return TRUE;
    }
    if (msg != WM_COMMAND) {
        return FALSE;
    }

    const int id = LOWORD(w);
    const bool checked = ::IsDlgButtonChecked(dialog, id) == BST_CHECKED;
    bool saved = true;
    if (id == IDOK || id == IDCANCEL) {
        EndDialog(dialog, id);
    }
    else if (HIWORD(w) == CBN_SELCHANGE && id == IDC_THEME) {
        const size_t index = ::SendDlgItemMessageW(dialog, id, CB_GETCURSEL, 0, 0);
        if (index < std::size(themes)) {
            saved = SetApplicationTheme(themes[index].mode);
            player->ApplyTheme();
            Style(dialog);
        }
    }
    else if (HIWORD(w) != BN_CLICKED) {
        return FALSE;
    }
    else if (id == IDC_ACRYLIC) {
        saved = SetAcrylicEnabled(checked);
        player->ApplyTheme();
    }
    else if (id == IDC_CLOSE_TO_TRAY) {
        player->mini.Dismiss(true);
        saved = player->tray.SetEnabled(checked);
        ::CheckDlgButton(dialog, id, player->tray.CloseToTray());
        if (checked && !player->tray.CloseToTray()) {
            ::MessageBoxW(dialog, Localize(L"tray_unavailable").c_str(), L"musikcube", MB_ICONWARNING);
            return TRUE;
        }
    }
    else if (id == IDC_FLIP_TRANSPORT) {
        saved = SetTransportControlsFlipped(checked);
        player->Relayout();
    }
    else if (id == IDC_METER_COLORS) {
        saved = SetPeakMeterColorsEnabled(checked);
        player->status.Invalidate(FALSE);
    }

    if (!saved) {
        ::MessageBoxW(dialog, Localize(L"theme_save_failed").c_str(), L"musikcube", MB_ICONWARNING);
    }
    return TRUE;
}
