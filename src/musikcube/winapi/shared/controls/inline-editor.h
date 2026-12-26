#pragma once
#include <windows.h>

namespace wtl {
    void AlignInlineEdit(HWND edit, RECT bounds);

    // Call from the edit subclass before forwarding WM_KEYDOWN and WM_CHAR.
    bool HandleInlineWordDelete(HWND edit, UINT message, WPARAM key);
}
