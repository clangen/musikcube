#include "measure.h"
#include "display-scale.h"
#include <algorithm>
#include <string>

namespace wtl {
    /* keep the control font selected while measuring a list of choices. */
    TextMetrics::TextMetrics(HWND control, HFONT font)
    : control(control)
    , dc(GetDC(control)) {
        if (!font) {
            font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
        }
        if (this->dc && font) {
            this->previous = SelectObject(this->dc, font);
        }
    }

    TextMetrics::~TextMetrics() {
        if (this->previous) {
            SelectObject(this->dc, this->previous);
        }
        if (this->dc) {
            ReleaseDC(this->control, this->dc);
        }
    }

    int TextMetrics::Width(std::wstring_view text) const {
        SIZE extent {};
        if (this->dc && !text.empty()) {
            GetTextExtentPoint32W(this->dc, text.data(), static_cast<int>(text.size()), &extent);
        }
        return extent.cx;
    }

    SIZE TextMetrics::Caption(int wrapWidth) const {
        const int length = GetWindowTextLengthW(this->control);
        if (!length || !this->dc) {
            return {};
        }

        std::wstring caption(length + 1, L'\0');
        const int copied = GetWindowTextW(this->control, caption.data(), length + 1);
        RECT bounds { 0, 0, wrapWidth, 0 };
        UINT flags = DT_CALCRECT | (wrapWidth ? DT_WORDBREAK : DT_SINGLELINE);
        if (GetWindowLongPtrW(this->control, GWL_STYLE) & SS_NOPREFIX) {
            flags |= DT_NOPREFIX;
        }
        DrawTextW(this->dc, caption.data(), copied, &bounds, flags);
        return { bounds.right, bounds.bottom };
    }

    int CaptionWidth(HWND control) {
        return TextMetrics(control).Caption().cx;
    }

    int ButtonWidth(HWND button, std::wstring_view alternate) {
        const auto scale = DisplayScale::For(button);
        const auto style = GetWindowLongPtrW(button, GWL_STYLE) & BS_TYPEMASK;
        const bool check =
            style == BS_AUTOCHECKBOX || style == BS_CHECKBOX || style == BS_3STATE || style == BS_AUTO3STATE;
        constexpr int mark = 13, gap = 4, padding = 8;
        const int width = alternate.empty() ? CaptionWidth(button) : TextMetrics(button).Width(alternate);
        return width + (check ? scale.Pixels(mark) + scale.Pixels(gap) : 2 * scale.Pixels(padding));
    }

    int FitComboDropDown(HWND combo) {
        const auto count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
        const TextMetrics metrics(combo);
        std::wstring text;
        int width = 0;
        for (LRESULT i = 0; i < count; ++i) {
            const auto length = SendMessageW(combo, CB_GETLBTEXTLEN, i, 0);
            if (length > 0) {
                text.resize(length + 1);
                SendMessageW(combo, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(text.data()));
                width = std::max(width, metrics.Width(std::wstring_view(text.data(), length)));
            }
        }

        constexpr int padding = 14;
        const UINT dpi = GetDpiForWindow(combo);
        width += GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + DisplayScale(dpi).Pixels(padding);
        MONITORINFO monitor { sizeof(monitor) };
        if (GetMonitorInfoW(MonitorFromWindow(combo, MONITOR_DEFAULTTONEAREST), &monitor)) {
            width = std::min(width, int(monitor.rcWork.right - monitor.rcWork.left));
        }
        SendMessageW(combo, CB_SETDROPPEDWIDTH, width, 0);
        return width;
    }
}
