#pragma once

#include <cursespp/ColorCell.h>

#include <functional>
#include <span>
#include <string>

namespace cursespp { namespace raw {
    /* each frontend supplies these two operations. flush commits both
    the curses panels and the visible image cells in one frame. */
    bool Supported();
    void Flush();

    struct Run {
        int x;
        int y;
        short background;
        bool black;
        std::span<const ColorCell> cells;
    };

    void ForEachRun(const std::function<void(const Run&)>& draw);

    struct Terminal {
        int (*width)(wchar_t);
        bool indexed { false };
        bool localPalette { false };
    };

    void ComposeAnsiFrame(std::string& output, const Terminal& terminal);
} }
