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
#include "RawOutput.h"

#include <cursespp/Colors.h>
#include <cursespp/IInput.h>
#include <cursespp/RawOutputWindow.h>
#include <cursespp/Window.h>
#include <cstdio>
#include <cstdlib>

using namespace cursespp;

namespace {
    bool drawPending = false;
    bool frozen = false;
    bool cursorVisible = false;

    void flushCurses() {
#ifdef MUSIKCUBE_TEST_PTY
        /* a PTY can split a single repaint across reads. give the test
        terminal the same frame boundaries as `raw::Flush()`. */
        static const bool synchronized = std::getenv("MUSIKCUBE_TEST_SYNC_OUTPUT") != nullptr;
        if (synchronized) {
            std::fputs("\033[?2026h", stdout);
            std::fflush(stdout);
            doupdate();
            std::fputs("\033[?2026l", stdout);
            std::fflush(stdout);
            return;
        }
#endif
        doupdate();
    }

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
}

int Screen::GetWidth() {
    return getmaxx(stdscr);
}

int Screen::GetHeight() {
    return getmaxy(stdscr);
}

bool Screen::SupportsRawOutput() {
    return raw::Supported();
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
        flushCurses();
        return;
    }

    update_panels();
    drawCursor(input);
    if (RawOutputWindow::GetRawPanelCount() != 0) [[unlikely]] {
        raw::Flush();
    }
    else {
        flushCurses();
    }
}
