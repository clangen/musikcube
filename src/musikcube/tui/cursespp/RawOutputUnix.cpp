#include <stdafx.h>

#include "RawOutput.h"

#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string_view>

using namespace cursespp;

namespace {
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
}

bool raw::Supported() {
    return rawMode() != RawMode::Disabled;
}

void raw::Flush() {
    static const Sync sync;
    static std::string output;
    ComposeAnsiFrame(output, {
        .width = wcwidth,
        .indexed = rawMode() == RawMode::Indexed,
    });
    output += sync.end;

    /* start the synchronized update only once the frame is ready.
    curses can bypass stdout's buffer, so flush the begin sequence
    before `doupdate()` to make sure it reaches the terminal first. */
    std::fputs(sync.begin.c_str(), stdout);
    std::fflush(stdout);
    doupdate();
    std::fwrite(output.data(), 1, output.size(), stdout);
    std::fflush(stdout);
}
