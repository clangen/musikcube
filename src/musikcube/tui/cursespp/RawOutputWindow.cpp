#include <stdafx.h>

#include <cursespp/RawOutputWindow.h>
#include "RawOutput.h"
#include <cursespp/Screen.h>

#include <algorithm>

using namespace cursespp;

namespace {
    constexpr short firstPair = Color::BlackBackground + 1;
    constexpr short cubeSize = 216;
    size_t rawPanels = 0;

    /* reserve one pair for each of six levels of red, green and blue.
    resolve the 216 colors once through the same palette as raw output.
    an RGB theme can reuse the first part of the terminal's color cube. */
    bool initNativePalette(short background) {
        if (COLORS < 256 || COLOR_PAIRS < firstPair + cubeSize) {
            return false;
        }

        /* a theme or transparency change can replace the background while
        the visualizer is closed. reuse the pairs while it stays the same. */
        short fg, bg;
        if (pair_content(firstPair, &fg, &bg) == OK && fg == Colors::PaletteIndex(0) && bg == background) {
            return true;
        }

        /* undo the rounding in `drawNative()` to get each pair's RGB
        value. set the pair we check for reuse last, in case one fails. */
        constexpr int step = 255 / 5;
        for (short i = cubeSize - 1; i >= 0; --i) {
            const int red = (i / 36) * step;
            const int green = (i / 6 % 6) * step;
            const int blue = (i % 6) * step;
            const uint32_t rgb = (red << 16) | (green << 8) | blue;
            if (init_pair(firstPair + i, Colors::PaletteIndex(rgb), background) == ERR) {
                return false;
            }
        }
        return true;
    }

    /* on terminals without raw output, draw the image into the
    curses window. if we run out of color pairs, use the shape of each
    character to show how bright that part of the image is. */
    void drawNative(WINDOW* window, std::span<const ColorCell> cells, bool palette) {
        const int width = getmaxx(window);
        size_t index = 0;
        for (const auto& cell : cells) {
            /* an upper half block uses the foreground for the top pixel and
            the background for the bottom one. our pairs only have one image
            color per cell, so average the two pixels. clearing the low bit
            of each channel keeps the shift from mixing adjacent channels. */
            const bool halves = cell.glyph == L'\u2580' && cell.bg != ColorCell::WindowBackground;
            const uint32_t rgb = halves ? ((cell.fg & 0xfefefe) + (cell.bg & 0xfefefe)) >> 1 : cell.fg;
            const int red = rgb >> 16;
            const int green = (rgb >> 8) & 255;
            const int blue = rgb & 255;
            wchar_t glyph = cell.glyph;
            if (palette) {
                /* round each channel to a level from 0 to 5. in palette
                order, blue changes every step, green every 6, red every 36. */
                const auto level = [](int component) {
                    return (component * 5 + 127) / 255;
                };
                const int pair = firstPair + 36 * level(red) + 6 * level(green) + level(blue);
                wattrset(window, COLOR_PAIR(pair));
                if (halves) {
                    glyph = L'\u2588';
                }
            }
            else if (halves) {
                /* denser characters put more ink on the screen. */
                glyph = L" .:-=+*#%@"[std::max({ red, green, blue }) * 9 / 255];
            }
            else if (std::max({ red, green, blue }) < 60) {
                /* hide dim details such as unlit spectrum bars. otherwise
                they'd look just as bright as the active bars. */
                glyph = L' ';
            }
            mvwaddnwstr(window, (int) (index / width), (int) (index % width), &glyph, 1);
            ++index;
        }
        wattrset(window, A_NORMAL);
    }
}

RawOutputWindow::RawOutputWindow() {
    this->SetFrameVisible(false);
}

RawOutputWindow::~RawOutputWindow() {
    /* by the time the base destructor runs, it can only call
    `Window::Destroy()`. update the raw panel count while we still can. */
    this->Destroy();
}

/* when this is zero, `Screen::Flush()` can skip walking the panel
stack. windows that draw through curses never enter the count. */
size_t RawOutputWindow::GetRawPanelCount() noexcept {
    return rawPanels;
}

/* read the pair that curses actually uses, including -1 when the user
lets the terminal supply the background. */
short RawOutputWindow::GetBackground() const {
    short foreground, background;
    const auto pair = PAIR_NUMBER(getbkgd(this->GetContent()));
    return pair_content(pair, &foreground, &background) == OK ? background : -1;
}

void RawOutputWindow::Destroy() {
    /* a resize can replace the panel while the window stays alive. drop
    the old panel from the count and discard the image sized for it. */
    const auto panel = this->GetContentPanel();
    if (panel && panel_userptr(panel)) {
        --rawPanels;
    }
    this->cells.clear();
    Window::Destroy();
}

void RawOutputWindow::Draw(std::span<const ColorCell> image) {
    if (!this->IsVisible() || image.size() != size_t(this->GetContentWidth()) * this->GetContentHeight()) {
        return;
    }

    /* the renderer can reuse its buffer as soon as we return. keep the
    whole image so closing a dialog can reveal the pixels underneath it
    even before the renderer sends another frame. */
    this->cells.assign(image.begin(), image.end());
    if (panel_userptr(this->GetContentPanel())) {
        /* the placeholder is already in place. request a screen update
        without asking curses to erase and repaint it on every frame. */
        this->Invalidate();
    }
    else {
        this->Redraw();
    }
}

void RawOutputWindow::OnRedraw() {
    if (this->cells.empty()) {
        return;
    }

    if (!Screen::SupportsRawOutput()) {
        const bool palette = initNativePalette(this->GetBackground());
        drawNative(this->GetContent(), this->cells, palette);
        return;
    }

    /* attach the window to its panel once. `raw::ForEachRun()` can
    then find the image while walking the panels in their drawing order. */
    auto panel = this->GetContentPanel();
    if (!panel_userptr(panel)) {
        set_panel_userptr(panel, this);
        ++rawPanels;
    }

    /* curses can't see the pixels we write directly to the terminal.
    if it thinks this area is blank, it may skip the spaces inside a new
    dialog and leave the image showing through. a nonbreaking space looks
    blank on any background but forces curses to paint ordinary spaces. */
    auto window = this->GetContent();
    cchar_t marker {};
    setcchar(&marker, L"\u00a0", A_NORMAL, PAIR_NUMBER(getbkgd(window)), nullptr);
    wbkgrndset(window, &marker);
    werase(window);
}

/* use the panel stack to keep images off dialogs and out of neighboring windows. */
void raw::ForEachRun(const std::function<void(const Run&)>& draw) {
    for (auto panel = panel_above(nullptr); panel; panel = panel_above(panel)) {
        const auto* surface = static_cast<const RawOutputWindow*>(panel_userptr(panel));
        if (!surface || !surface->IsVisible()) {
            continue;
        }
        auto* window = panel_window(panel);
        const auto cells = surface->GetCells();
        const auto background = surface->GetBackground();
        const bool black = PAIR_NUMBER(getbkgd(window)) == Color::BlackBackground;
        const int left = getbegx(window);
        /* curses may resize the panel before the application has laid it
        out again. keep the stride of the saved image and draw only the
        part that fits both the current panel and the terminal. */
        const int width = surface->GetContentWidth();
        const int right = std::min(left + std::min(width, getmaxx(window)), Screen::GetWidth());
        const int rows =
            std::min({ surface->GetContentHeight(), getmaxy(window), Screen::GetHeight() - getbegy(window) });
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

                draw({
                    .x = x,
                    .y = y,
                    .background = background,
                    .black = black,
                    .cells = cells.subspan(row * width + x - left, stop - x),
                });
                x = stop;
            }
        }
    }
}
