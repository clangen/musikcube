#pragma once
#include <windows.h>

namespace wtl { namespace Theme {
    // The menu remains owned by the caller and can be destroyed after this returns.
    int TrackMenu(HMENU menu, UINT flags, int x, int y, HWND owner);
    bool MeasureMenu(MEASUREITEMSTRUCT& item);
    bool DrawMenu(const DRAWITEMSTRUCT& item);
    bool MenuChar(HMENU menu, wchar_t character, LRESULT& result);
}}
