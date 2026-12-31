#include <stdafx.h>

#include "RawOutput.h"

#include <utf8.h>
#include <wcwidth.h>

/* PDCurses can activate a separate screen buffer. stdout still points
to the original console in that case. */
extern "C" HANDLE pdc_con_out;

using namespace cursespp;

bool raw::Supported() {
    /* wincon only advertises its extended palette with VT support. */
    return COLORS >= 256;
}

void raw::Flush() {
    static std::string output;
    ComposeAnsiFrame(output, {
        .width = mk_wcwidth,
        .localPalette = true,
    });
    static std::wstring wide;
    wide.clear();
    utf8::utf8to16(output.begin(), output.end(), std::back_inserter(wide));
    doupdate();

    /* PDCurses turns VT processing off after writing each color.
    disable line wrap so the last cell won't scroll the screen. */
    DWORD mode;
    if (!GetConsoleMode(pdc_con_out, &mode) ||
        !SetConsoleMode(pdc_con_out,
            (mode | ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING) & ~ENABLE_WRAP_AT_EOL_OUTPUT))
    {
        return;
    }
    size_t offset = 0;
    while (offset < wide.size()) {
        DWORD written;
        if (!WriteConsoleW(pdc_con_out, wide.data() + offset, static_cast<DWORD>(wide.size() - offset), &written,
                nullptr) || !written)
        {
            break;
        }
        offset += written;
    }
    SetConsoleMode(pdc_con_out, mode);
}
