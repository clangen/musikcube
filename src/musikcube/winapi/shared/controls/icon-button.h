#pragma once
#include <windows.h>

namespace wtl {
    class IconButton {
    public:
        // Supply a square in device pixels. Use CLR_INVALID for the background
        // to keep an existing translucent panel visible beneath the circle.
        static constexpr int RoundSize = 18;
        static void DrawCircle(
            HDC dc, const RECT& button, COLORREF color, COLORREF background, bool focused = false, double opacity = 1);
        static void DrawPlus(HDC dc, const RECT& button);

        // Set the icon with BM_SETIMAGE and forward WM_DRAWITEM to Draw.
        enum class Surface { Panel, TabStrip };
        static bool Attach(HWND button, Surface surface = Surface::Panel);
        static void Draw(const DRAWITEMSTRUCT& item, int iconSize, bool highlighted = false);
    };
}
