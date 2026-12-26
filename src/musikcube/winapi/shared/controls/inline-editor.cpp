#include "inline-editor.h"
#include <commctrl.h>
#include <algorithm>

namespace wtl {
    void AlignInlineEdit(HWND edit, RECT bounds) {
        HDC dc = ::GetDC(edit);
        HFONT font = reinterpret_cast<HFONT>(::SendMessageW(edit, WM_GETFONT, 0, 0));
        auto previous = SelectObject(dc, font ? font : GetStockObject(DEFAULT_GUI_FONT));
        TEXTMETRICW metrics {};
        GetTextMetricsW(dc, &metrics);
        SelectObject(dc, previous);
        ::ReleaseDC(edit, dc);
        int height = bounds.bottom - bounds.top;
        RECT format { 0, std::max(0, (height - int(metrics.tmHeight)) / 2), std::max(0L, bounds.right - bounds.left),
            height };
        ::SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
        ::SendMessageW(edit, EM_SETRECTNP, 0, reinterpret_cast<LPARAM>(&format));
    }

    bool HandleInlineWordDelete(HWND edit, UINT message, WPARAM key) {
        const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

        if (message == WM_CHAR) {
            // TranslateMessage can queue DEL for Ctrl+Backspace even when keydown was handled.
            return key == 0x7f || (control && key == VK_BACK);
        }

        if (message != WM_KEYDOWN || !control || (GetKeyState(VK_MENU) & 0x8000) ||
            (key != VK_BACK && key != VK_DELETE))
        {
            return false;
        }

        DWORD start = 0, end = 0;
        ::SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&start), reinterpret_cast<LPARAM>(&end));

        if (start == end) {
            // Let Windows find the word boundary using the edit control's own navigation rules.
            DefSubclassProc(edit, WM_KEYDOWN, key == VK_BACK ? VK_LEFT : VK_RIGHT, 0);
            DWORD movedStart = 0, movedEnd = 0;
            ::SendMessageW(edit, EM_GETSEL, reinterpret_cast<WPARAM>(&movedStart), reinterpret_cast<LPARAM>(&movedEnd));
            start = std::min(start, movedStart);
            end = std::max(end, movedEnd);
            ::SendMessageW(edit, EM_SETSEL, start, end);
        }

        if (start != end) {
            ::SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L""));
        }

        return true;
    }
}
