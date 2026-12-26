#pragma once
#include <windows.h>
#include <functional>

namespace wtl {
    class ListBox {
    public:
        // Attach to an owner-drawn list box. Keep drawing each complete row in
        // the parent's WM_DRAWITEM handler. The decorator supplies its buffer.
        static bool Attach(HWND list);

        // For decorators that temporarily position the rows themselves. Use
        // the same buffer and WM_DRAWITEM routing as a normal list paint.
        static LRESULT Paint(HWND list, UINT message, WPARAM w, const std::function<void(HDC)>& draw);
    };
}
