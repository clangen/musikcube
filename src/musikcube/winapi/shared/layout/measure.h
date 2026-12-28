#pragma once

#include <windows.h>
#include <string_view>

namespace wtl {
    /* all widths are in device pixels, using the control's current font. */
    class TextMetrics {
    public:
        explicit TextMetrics(HWND control, HFONT font = nullptr);
        ~TextMetrics();
        TextMetrics(const TextMetrics&) = delete;
        TextMetrics& operator=(const TextMetrics&) = delete;

        int Width(std::wstring_view text) const;
        SIZE Caption(int wrapWidth = 0) const;

    private:
        HWND control;
        HDC dc;
        HGDIOBJ previous = nullptr;
    };

    int CaptionWidth(HWND control);
    int ButtonWidth(HWND button, std::wstring_view alternate = {});

    /* let long choices use more space than the closed control. returns
    the preferred width including the drop arrow. */
    int FitComboDropDown(HWND combo);
}
