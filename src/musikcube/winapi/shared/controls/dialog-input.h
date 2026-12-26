#pragma once
#include <windows.h>
#include <optional>
#include <string>

namespace wtl {
    // WM_SETREDRAW(TRUE) can reveal a hidden window. Check the control's
    // own style since its parent may still be under construction.
    class ScopedRedrawPause {
    public:
        explicit ScopedRedrawPause(HWND target)
        : window((GetWindowLongPtrW(target, GWL_STYLE) & WS_VISIBLE) ? target : nullptr) {
            if (window) {
                SendMessageW(window, WM_SETREDRAW, FALSE, 0);
            }
        }

        ~ScopedRedrawPause() {
            if (window) {
                SendMessageW(window, WM_SETREDRAW, TRUE, 0);
                RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
            }
        }

        ScopedRedrawPause(const ScopedRedrawPause&) = delete;
        ScopedRedrawPause& operator=(const ScopedRedrawPause&) = delete;

    private:
        HWND window;
    };

    // Rebuild a dropdown in one pass. Even when its parent isn't painting,
    // a native combo box can redraw its own list for every CB_ADDSTRING.
    class ComboBoxUpdate {
    public:
        explicit ComboBoxUpdate(HWND control)
        : control(control)
        , pause(control) {
            SendMessageW(control, CB_RESETCONTENT, 0, 0);
        }

        ComboBoxUpdate(const ComboBoxUpdate&) = delete;
        ComboBoxUpdate& operator=(const ComboBoxUpdate&) = delete;

        void Add(const std::wstring& text, LPARAM value, bool selected) {
            const auto index = SendMessageW(control, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
            if (index < 0) {
                return;
            }

            SendMessageW(control, CB_SETITEMDATA, index, value);
            if (selected) {
                SendMessageW(control, CB_SETCURSEL, index, 0);
            }
        }

    private:
        HWND control;
        ScopedRedrawPause pause;
    };

    inline std::wstring DialogText(HWND dialog, int id) {
        std::wstring text(GetWindowTextLengthW(GetDlgItem(dialog, id)) + 1, 0);
        text.resize(GetDlgItemTextW(dialog, id, text.data(), static_cast<int>(text.size())));
        return text;
    }

    inline std::optional<UINT> DialogUnsigned(HWND dialog, int id) {
        // ES_NUMBER can still receive pasted text. GetDlgItemInt alone
        // accepts a numeric prefix and silently drops any trailing text.
        const auto text = DialogText(dialog, id);
        if (text.empty() || text.find_first_not_of(L"0123456789") != std::wstring::npos) {
            return std::nullopt;
        }

        BOOL valid = FALSE;
        const UINT value = GetDlgItemInt(dialog, id, &valid, FALSE);
        if (!valid) {
            return std::nullopt;
        }

        return value;
    }
}
