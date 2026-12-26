#include "layout/display-scale.h"
#include "layout/window-placement.h"
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <initializer_list>

int main() {
    // Non-integer DPI and zoom must be combined before rounding. This
    // keeps 8-point text and adjacent controls on the same scale.
    for (UINT dpi : { 96, 110, 120, 132, 144, 168, 192, 216, 240, 288 }) {
        for (int zoom : { 70, 90, 100, 110, 125, 150, 180 }) {
            const wtl::DisplayScale scale(dpi, zoom);
            const auto factor = dpi / 96.0 * zoom / 100;
            assert(scale.FontHeight(8) == -static_cast<int>(8 * dpi * zoom / 7200.0 + 0.5));

            for (int logical : { 3, 4, 8, 16, 26, 34, 62, 650, 1000 }) {
                const int pixels = scale.Pixels(logical);
                assert(std::abs(pixels - logical * factor) <= 0.500001);
                assert(std::abs(scale.Logical(pixels) - logical) <= 1);
            }
        }
    }

    // Changing monitors and changing app zoom are independent operations.
    const wtl::DisplayScale zoomed(120, 120);
    const wtl::DisplayScale native(144);
    assert(zoomed.Pixels(26) == 39);
    assert(zoomed.Pixels(26) == native.Pixels(26));
    assert(zoomed.FontHeight(8) == native.FontHeight(8));

    // Scale the client while leaving the non-client frame at the monitor DPI.
    const RECT frame { 100, 100, 1116, 790 };
    const SIZE client { 1000, 650 };
    const RECT work { 0, 0, 1280, 900 };
    const auto larger = wtl::ZoomBounds(frame, client, 100, 110, work);
    assert(larger.left == 50 && larger.top == 68);
    assert(larger.right - larger.left == 1116 && larger.bottom - larger.top == 755);

    // The work area may constrain both dimensions. Reset uses the same anchor.
    const auto capped = wtl::ZoomBounds(frame, client, 100, 180, work);
    assert(EqualRect(&capped, &work));
    const auto reset = wtl::ZoomBounds(frame, client, 100, 100, work);
    assert(EqualRect(&reset, &frame));

    // A manually resized window on a monitor to the left of the primary
    // display becomes the reference at its current zoom level.
    const RECT leftMonitor { -1920, 0, 0, 1040 };
    const auto smaller = wtl::ZoomBounds({ -1910, 0, -694, 820 }, { 1200, 780 }, 120, 100, leftMonitor);
    assert(smaller.left == -1810 && smaller.top == 65);
    assert(smaller.right - smaller.left == 1016 && smaller.bottom - smaller.top == 690);
}
