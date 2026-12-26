#pragma once
#include "theme.h"

namespace wtl {
    inline void ApplyCaptionTheme(HWND window) {
        Theme::ApplyCaption(window);
    }
}
