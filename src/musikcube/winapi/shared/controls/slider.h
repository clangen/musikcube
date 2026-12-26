#pragma once
#include <windows.h>
#include <commctrl.h>

namespace wtl {
    class Slider {
    public:
        // Forward the trackbar's NM_CUSTOMDRAW notification to Draw.
        static bool Attach(HWND bar);
        static LRESULT Draw(const NMCUSTOMDRAW& draw, bool centered = false);
    };
}
