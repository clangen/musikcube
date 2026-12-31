#include <stdafx.h>

#include "RawOutput.h"
#include <cursespp/Colors.h>

#include <charconv>
#include <utf8.h>

using namespace cursespp;

namespace {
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
}

void raw::ComposeAnsiFrame(std::string& output, const Terminal& terminal) {
    /* save and restore the cursor and text attributes around the images.
    curses relies on finding the terminal as it left it on the next draw. */
    output = "\0337\033[0m";
    const bool indexed = terminal.indexed;
    const auto color = [indexed](uint32_t rgb) -> uint32_t {
        return indexed ? Colors::PaletteIndex(rgb) : rgb;
    };
    ForEachRun([&](const Run& run) {
        auto unpainted = !indexed && run.black ? 0u : ColorCell::WindowBackground;
        /* wincon keeps custom palette entries inside PDCurses. sending
        the index directly would select the terminal's original color. */
        short red, green, blue;
        if (terminal.localPalette && !run.black && run.background >= 16 &&
            color_content(run.background, &red, &green, &blue) == OK)
        {
            const auto channel = [](short value) { return (value * 255 + 500) / 1000; };
            unpainted = (channel(red) << 16) | (channel(green) << 8) | channel(blue);
        }
        uint32_t foreground = UINT32_MAX;
        uint32_t background = UINT32_MAX;
        /* the terminal counts rows and columns from one. move once
        per visible stretch, then let each glyph advance the cursor. */
        output += "\033[";
        appendNumber(output, run.y + 1);
        output += ';';
        appendNumber(output, run.x + 1);
        output += 'H';
        for (const auto& cell : run.cells) {
            const auto bg = cell.bg == ColorCell::WindowBackground ? unpainted : color(cell.bg);
            if (bg != background) {
                background = bg;
                if (bg != ColorCell::WindowBackground) {
                    appendColor(output, bg, false, indexed);
                }
                else if (run.background < 0) {
                    /* restore the terminal default, including transparency. */
                    output += "\033[49m";
                }
                else {
                    /* curses themes already use a palette index, even
                    when the image itself is in true color. */
                    appendColor(output, run.background, false, true);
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
            utf8::append(terminal.width(cell.glyph) == 1 ? cell.glyph : L' ', std::back_inserter(output));
        }
    });
    output += "\033[0m\0338";
}
