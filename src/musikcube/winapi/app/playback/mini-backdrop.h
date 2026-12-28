#pragma once
#include "mini-visual.h"

namespace mini {
    /* attach a clipped host backdrop for the lifetime of the popup's
    backing window. the layered foreground owns all tint and controls. */
    bool AttachBackdrop(HWND window, const Layout& bounds);
}
