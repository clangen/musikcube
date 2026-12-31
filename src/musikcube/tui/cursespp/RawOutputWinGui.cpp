#include <stdafx.h>

#include "RawOutput.h"
#include <cursespp/Colors.h>

using namespace cursespp;

namespace {
    constexpr int firstPair = Color::BlackBackground + 1;

    /* WinGUI addresses RGB colors as 256 plus a Windows COLORREF. */
    int directColor(uint32_t rgb) {
        return 256 + RGB(rgb >> 16, rgb >> 8, rgb);
    }
}

bool raw::Supported() {
    return COLORS >= 256 + (1 << 24) && COLOR_PAIRS - firstPair >= LINES * COLS;
}

void raw::Flush() {
    /* recycle pairs across frames. request one repaint up front so PDCurses
    doesn't scan the screen for every pair that changes. */
    clearok(curscr, TRUE);
    const int x = getcurx(curscr);
    const int y = getcury(curscr);
    int next = firstPair;
    std::vector<chtype> line;
    ForEachRun([&](const Run& run) {
        const int background = run.black ? directColor(0) : run.background;
        line.clear();
        for (const auto& cell : run.cells) {
            const int fg = directColor(cell.fg);
            const int bg = cell.bg == ColorCell::WindowBackground ? background : directColor(cell.bg);
            int pair = find_pair(fg, bg);
            if (pair < firstPair || pair >= next) {
                pair = next++;
                init_extended_pair(pair, fg, bg);
            }
            line.push_back(COLOR_PAIR(pair) | cell.glyph);
        }
        mvwaddchnstr(curscr, run.y, run.x, line.data(), static_cast<int>(line.size()));
    });
    wmove(curscr, y, x);
    doupdate();
}
