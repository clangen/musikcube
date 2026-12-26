#pragma once
#include <windows.h>
#include <functional>

namespace wtl {
    class Label {
    public:
        // Decorate an existing text static. SS_OWNERDRAW controls keep their
        // WM_DRAWITEM handler, which must paint the whole label in one pass.
        static bool Attach(HWND label);

        // The painter draws an opaque heading in a buffer for screen updates
        // and resize previews alike. It is released when the label is destroyed.
        using Painter = std::function<void(HWND, HDC, RECT)>;
        static bool Attach(HWND label, Painter paint);
    };
}
