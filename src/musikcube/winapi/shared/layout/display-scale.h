#pragma once

#include <windows.h>

namespace wtl {
    // Combine zoom and monitor DPI before rounding. A control can belong to
    // a floating window on a different monitor from its application frame.
    class DisplayScale {
    public:
        explicit DisplayScale(UINT dpi, int zoomPercent = 100)
        : factor(static_cast<int>(dpi) * zoomPercent) {}

        static DisplayScale For(HWND window, int zoomPercent = 100) {
            // During WM_DPICHANGED, the host can have its new DPI before
            // every child has processed its own change notification.
            return DisplayScale(GetDpiForWindow(GetAncestor(window, GA_ROOT)), zoomPercent);
        }

        int Pixels(int logical) const { return MulDiv(logical, factor, DefaultFactor); }
        int Logical(int pixels) const { return MulDiv(pixels, DefaultFactor, factor); }
        int FontHeight(int points) const { return -MulDiv(points, factor, PointsPerInch * 100); }

    private:
        static constexpr int DefaultFactor = USER_DEFAULT_SCREEN_DPI * 100;
        static constexpr int PointsPerInch = 72;
        int factor;
    };
}
