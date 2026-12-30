//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include <stdafx.h>
#include <cursespp/Screen.h>

#include <cursespp/Colors.h>
#include <cursespp/IInput.h>
#include <cursespp/RawOutputWindow.h>
#include <cursespp/Window.h>

#ifndef WIN32
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string_view>
#include <utf8.h>
#endif

using namespace cursespp;

namespace {
    bool drawPending = false;
    bool frozen = false;
    bool cursorVisible = false;

    /* refresh the focused input last so curses leaves the cursor at the
    insertion point even if another window just redrew. */
    void drawCursor(IInput* input) {
        const auto* window = dynamic_cast<Window*>(input);
        auto* content = window ? window->GetContent() : nullptr;
        if (content) {
            if (!cursorVisible) {
                curs_set(1);
                cursorVisible = true;
            }
            wtimeout(content, IDLE_TIMEOUT_MS);
            wmove(content, 0, (int) input->Position());
            wnoutrefresh(content);
        }
        else if (cursorVisible) {
            curs_set(0);
#ifdef PDCURSES_WINGUI
            /* WinGUI only repaints the old cursor cell when the cursor moves.
            park it while hidden so an unchanged input cannot retain the caret. */
            mvcur(0, 0, 0, 0);
#endif
            cursorVisible = false;
        }
    }

#ifndef WIN32
    /* `tigetstr()` returns null for a missing value and -1 for an unknown
    string name. callers only need to know if there's a usable sequence. */
    const char* capability(const char* name) {
        const char* value = tigetstr(name);
        return value && value != (char*) -1 && *value ? value : nullptr;
    }

    /* terminfo entries advertise true color in several ways. a terminal
    using a generic xterm-256color entry may only tell us via COLORTERM. */
    bool supportsRGB() {
        if (COLORS >= (1 << 24) || tigetflag("Tc") == 1 || tigetflag("RGB") == 1 || tigetnum("RGB") > 0 ||
            capability("RGB") || (capability("setrgbf") && capability("setrgbb")))
        {
            return true;
        }
        if (const char* value = std::getenv("COLORTERM")) {
            const std::string_view hint(value);
            return hint == "truecolor" || hint == "24bit";
        }
        return false;
    }

    enum class RawMode { Disabled, Indexed, TrueColor };

    /* raw output needs cursor positioning, a single-column nonbreaking
    space for the placeholder, and either RGB or 256 colors. */
    RawMode detectRawMode() {
        const char* term = std::getenv("TERM");
        const std::string_view name = term ? term : "";
        const bool rgb = supportsRGB();
        /* a text console can inherit COLORTERM from a desktop session
        even when it can't display those colors. fbterm advertises 256
        colors but uses its own escape sequences to select them. */
        if (!name.starts_with("linux") && name != "fbterm" && name != "dumb" && name != "cons25" && name != "vt100" &&
            capability("cup") && (COLORS >= 256 || rgb) && wcwidth(L'\u00a0') == 1)
        {
            return rgb ? RawMode::TrueColor : RawMode::Indexed;
        }
        return RawMode::Disabled;
    }

    RawMode rawMode() {
        static const auto mode = detectRawMode();
        return mode;
    }

    /* ask the terminal to show the curses update and the image together
    so the user doesn't see the placeholder between writes. */
    struct Sync {
        Sync() {
            /* prefer the terminal's own begin/end sequences. if terminfo
            omits Sync, try the common synchronized update mode (2026). */
            if (const auto sequence = capability("Sync")) {
                /* Sync takes 1 to begin and 2 to end. copy the first
                expansion before `tparm()` reuses its buffer. */
                if (const auto start = tparm(sequence, 1L)) {
                    std::string prefix(start);
                    if (const auto stop = tparm(sequence, 2L)) {
                        this->begin = std::move(prefix);
                        this->end = stop;
                    }
                }
            }
        }

        std::string begin { "\033[?2026h" };
        std::string end { "\033[?2026l" };
    };

    /* a frame can contain thousands of color changes. write the decimal
    digits into a small buffer to avoid creating a string for each number. */
    void appendNumber(std::string& output, unsigned value) {
        char digits[10];
        output.append(digits, std::to_chars(digits, digits + sizeof(digits), value).ptr);
    }

    /* 38 selects the text color and 48 selects the background. the next
    number tells the terminal to read a palette index (5) or three RGB
    components (2). selecting an index leaves the palette unchanged. */
    void appendColor(std::string& output, uint32_t rgb, bool foreground, bool indexed) {
        output += foreground ? "\033[38;" : "\033[48;";
        if (indexed) {
            output += "5;";
            appendNumber(output, rgb);
        }
        else {
            output += "2;";
            appendNumber(output, rgb >> 16);
            output += ';';
            appendNumber(output, (rgb >> 8) & 255);
            output += ';';
            appendNumber(output, rgb & 255);
        }
        output += 'm';
    }

    /* append only the visible parts of one image. raw output bypasses
    curses, so writing a whole row could paint over a dialog in the middle.
    in that case we draw the left side, jump past the dialog, then draw
    the right side. */
    void compose(std::string& output, PANEL* panel, const RawOutputWindow& surface, bool indexed) {
        auto window = panel_window(panel);
        const auto cells = surface.GetCells();
        const auto windowBackground = surface.GetBackground();
        /* the terminal's black palette entry may be tinted. use literal
        black when requested and leave all other pairs to the theme. */
        const auto unpainted = !indexed && PAIR_NUMBER(getbkgd(window)) == Color::BlackBackground
            ? 0u
            : ColorCell::WindowBackground;

        /* compare colors after mapping them to the terminal's palette.
        nearby RGB values often select the same entry. */
        const auto color = [indexed](uint32_t rgb) -> uint32_t {
            return indexed ? Colors::PaletteIndex(rgb) : rgb;
        };
        const int left = getbegx(window);
        /* curses may resize the panel before the application has laid it
        out again. keep the stride of the saved image and draw only the
        part that fits both the current panel and the terminal. */
        const int width = surface.GetContentWidth();
        const int right = std::min(left + std::min(width, getmaxx(window)), Screen::GetWidth());
        const int rows =
            std::min({ surface.GetContentHeight(), getmaxy(window), Screen::GetHeight() - getbegy(window) });
        uint32_t foreground = UINT32_MAX;
        uint32_t background = UINT32_MAX;
        for (int row = 0; row < rows; ++row) {
            const int y = getbegy(window) + row;
            for (int x = left; x < right;) {
                /* if a panel covers x, skip to its right edge and check again
                in case another panel overlaps it. otherwise we can draw
                from x up to the nearest panel that starts to our right. */
                int stop = right;
                int skip = x;
                for (auto above = panel_above(panel); above; above = panel_above(above)) {
                    auto cover = panel_window(above);
                    if (y < getbegy(cover) || y >= getbegy(cover) + getmaxy(cover)) {
                        continue;
                    }
                    const int start = getbegx(cover);
                    if (start > x) {
                        stop = std::min(stop, start);
                    }
                    else {
                        skip = std::max(skip, start + getmaxx(cover));
                    }
                }
                if (skip > x) {
                    x = skip;
                    continue;
                }

                /* the terminal counts rows and columns from one. move once
                per visible stretch, then let each glyph advance the cursor. */
                output += "\033[";
                appendNumber(output, y + 1);
                output += ';';
                appendNumber(output, x + 1);
                output += 'H';
                for (; x < stop; ++x) {
                    const auto& cell = cells[row * width + x - left];
                    const auto bg = cell.bg == ColorCell::WindowBackground ? unpainted : color(cell.bg);
                    if (bg != background) {
                        background = bg;
                        if (bg != ColorCell::WindowBackground) {
                            appendColor(output, bg, false, indexed);
                        }
                        else if (windowBackground < 0) {
                            /* restore the terminal default, including transparency. */
                            output += "\033[49m";
                        }
                        else {
                            /* curses themes already use a palette index, even
                            when the image itself is in true color. */
                            appendColor(output, windowBackground, false, true);
                        }
                    }
                    if (cell.glyph != L' ') {
                        const auto fg = color(cell.fg);
                        if (fg != foreground) {
                            foreground = fg;
                            appendColor(output, foreground, true, indexed);
                        }
                    }
                    /* each cell must advance exactly one column. a wider
                    glyph at the edge could overwrite the adjacent window. */
                    utf8::append(wcwidth(cell.glyph) == 1 ? cell.glyph : L' ', std::back_inserter(output));
                }
            }
        }
    }
#endif
}

int Screen::GetWidth() {
    return getmaxx(stdscr);
}

int Screen::GetHeight() {
    return getmaxy(stdscr);
}

bool Screen::SupportsRawOutput() {
#ifdef WIN32
    /* both Windows frontends draw through PDCurses. the GUI has no
    terminal to receive escape sequences written to stdout. */
    return false;
#else
    return rawMode() != RawMode::Disabled;
#endif
}

void Screen::RequestUpdate() {
    drawPending = true;
}

void Screen::Invalidate() {
    werase(stdscr);
    Screen::RequestUpdate();
}

void Screen::SetFrozen(bool value) {
    if (frozen != value) {
        frozen = value;
        Screen::Invalidate();
    }
}

/* several windows can request a redraw during one pass through the event
loop. wait until focus and panel order have settled, then draw once. */
void Screen::Flush(IInput* input) {
    if (!drawPending) {
        return;
    }
    drawPending = false;

    if (frozen) {
        /* the old panels no longer fit. draw just the warning so a pending
        visualizer frame can't cover it or write past the screen edges. */
        const auto color = Color(Color::TextError);
        werase(stdscr);
        wattron(stdscr, color);
        mvwaddstr(stdscr, 0, 0, "terminal too small");
        wattroff(stdscr, color);
        wnoutrefresh(stdscr);
        drawCursor(nullptr);
        doupdate();
        return;
    }

    update_panels();
    drawCursor(input);
    Screen::FlushPanels();
}

/* ordinary screens only need `doupdate()`. when raw panels are present,
use the same panel stack as curses to decide which image cells are visible. */
void Screen::FlushPanels() {
#ifndef WIN32
    if (RawOutputWindow::GetRawPanelCount() != 0) [[unlikely]] {
        const bool indexed = rawMode() == RawMode::Indexed;
        static const Sync sync;
        static std::string output;

        /* save and restore the cursor and text attributes around the images.
        curses relies on finding the terminal as it left it on the next draw. */
        output = "\0337\033[0m";
        for (auto panel = panel_above(nullptr); panel; panel = panel_above(panel)) {
            const auto* surface = static_cast<const RawOutputWindow*>(panel_userptr(panel));
            if (surface && surface->IsVisible()) {
                compose(output, panel, *surface, indexed);
            }
        }
        output += "\033[0m\0338";
        output += sync.end;

        /* start the synchronized update only once the frame is ready.
        curses can bypass stdout's buffer, so flush the begin sequence
        before `doupdate()` to make sure it reaches the terminal first. */
        std::fputs(sync.begin.c_str(), stdout);
        std::fflush(stdout);
        doupdate();
        std::fwrite(output.data(), 1, output.size(), stdout);
        std::fflush(stdout);
        return;
    }
#endif
    doupdate();
}
