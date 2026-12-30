#pragma once

#include <cstdint>

namespace cursespp {
    /* one terminal column with 0xRRGGBB foreground and background colors. */
    struct ColorCell {
        /* leave the background to the window unless it carries a pixel
        of its own, as it does for the lower half of a block. */
        static constexpr uint32_t WindowBackground = 1u << 24;

        wchar_t glyph { L' ' };
        uint32_t fg { 0 };
        uint32_t bg { WindowBackground };
    };
}
