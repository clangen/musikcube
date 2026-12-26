#pragma once
#include <windows.h>
#include <string>

class Spectrum;

void DrawSummaryBar(HWND window, HDC target, RECT bounds, HFONT font, const wchar_t* caption, const Spectrum* spectrum);

// A single owner-drawn block keeps the heading and wrapped diagnostic
// centered together. It has no text selection or focus behavior.
struct ConnectionMessage {
    std::wstring title;
    std::wstring detail;
    HFONT connectingFont = nullptr; // Borrowed from the frame.
    HFONT headingFont = nullptr;
    HFONT detailFont = nullptr;
    int gap = 0;
    bool connecting = false;

    void SetFonts(HFONT regular, int headingSize, int detailSize, int spacing);
    void ClearFonts();
    int Height(HWND window, int width) const;
    void Draw(HWND window, HDC target, RECT bounds) const;

private:
    HFONT TitleFont() const { return connecting ? connectingFont : headingFont; }
};
