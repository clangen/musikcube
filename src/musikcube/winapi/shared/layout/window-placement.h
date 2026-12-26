#pragma once
#include <windows.h>
#include "display-scale.h"
#include <algorithm>

namespace wtl {
    // Zoom the client area around the original window center. The caption and
    // borders follow Windows display scaling independently of application zoom.
    inline RECT ZoomBounds(RECT frame, SIZE client, int from, int to, RECT work) {
        const LONG width =
            std::min(work.right - work.left, frame.right - frame.left - client.cx + MulDiv(client.cx, to, from));
        const LONG height =
            std::min(work.bottom - work.top, frame.bottom - frame.top - client.cy + MulDiv(client.cy, to, from));
        const LONG left =
            std::clamp(frame.left + (frame.right - frame.left - width) / 2, work.left, work.right - width);
        const LONG top =
            std::clamp(frame.top + (frame.bottom - frame.top - height) / 2, work.top, work.bottom - height);
        return { left, top, left + width, top + height };
    }

    class WindowZoom {
    public:
        void Resize(HWND window, int from, int to) {
            RECT frame {};
            MONITORINFO monitor { sizeof(monitor) };
            if (IsZoomed(window) || IsIconic(window) || !GetWindowRect(window, &frame) ||
                !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor))
            {
                anchorZoom = 0;
                return;
            }

            // Keep an unclamped reference across successive keystrokes so a
            // zoom reset is exact, even after hitting a screen edge. A manual
            // move or resize establishes a new reference at the current zoom.
            const auto dpi = GetDpiForWindow(window);
            if (!anchorZoom || dpi != anchorDpi || !EqualRect(&frame, &lastFrame)) {
                RECT client {};
                GetClientRect(window, &client);
                anchorFrame = frame;
                anchorClient = { client.right, client.bottom };
                anchorZoom = from;
                anchorDpi = dpi;
            }

            const auto next = ZoomBounds(anchorFrame, anchorClient, anchorZoom, to, monitor.rcWork);
            if (!EqualRect(&frame, &next)) {
                SetWindowPos(window, nullptr, next.left, next.top, next.right - next.left, next.bottom - next.top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
            }
            GetWindowRect(window, &lastFrame);
        }

    private:
        RECT anchorFrame {}, lastFrame {};
        SIZE anchorClient {};
        int anchorZoom = 0;
        UINT anchorDpi = 0;
    };

    inline void ApplyDpiBounds(HWND window, LPARAM suggested) {
        const auto& r = *reinterpret_cast<const RECT*>(suggested);
        SetWindowPos(window, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // The desired size is a client area in logical pixels. Account for the
    // monitor's actual frame and caption before fitting it to the work area.
    inline void SizeInitialWindow(HWND window, SIZE client) {
        const UINT dpi = GetDpiForWindow(window);
        const DisplayScale scale(dpi);
        RECT outer { 0, 0, scale.Pixels(client.cx), scale.Pixels(client.cy) };
        AdjustWindowRectExForDpi(&outer, GetWindowLongW(window, GWL_STYLE), GetMenu(window) != nullptr,
            GetWindowLongW(window, GWL_EXSTYLE), dpi);
        LONG width = outer.right - outer.left;
        LONG height = outer.bottom - outer.top;
        MONITORINFO info { sizeof(info) };

        if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info)) {
            width = std::min(width, info.rcWork.right - info.rcWork.left);
            height = std::min(height, info.rcWork.bottom - info.rcWork.top);
        }

        SetWindowPos(window, nullptr, 0, 0, width, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    inline void CenterWindowInWorkArea(HWND window, HWND owner = nullptr) {
        const HMONITOR monitor = MonitorFromWindow(owner ? owner : window, MONITOR_DEFAULTTONEAREST);
        MONITORINFO info { sizeof(info) };
        RECT windowBounds {};

        if (!GetMonitorInfoW(monitor, &info) || !GetWindowRect(window, &windowBounds)) {
            return;
        }

        RECT anchor = info.rcWork;

        if (owner && !IsIconic(owner)) {
            GetWindowRect(owner, &anchor);
        }

        const LONG width = windowBounds.right - windowBounds.left;
        const LONG height = windowBounds.bottom - windowBounds.top;
        const LONG x = std::clamp(anchor.left + (anchor.right - anchor.left - width) / 2, info.rcWork.left,
            std::max(info.rcWork.left, info.rcWork.right - width));
        const LONG y = std::clamp(anchor.top + (anchor.bottom - anchor.top - height) / 2, info.rcWork.top,
            std::max(info.rcWork.top, info.rcWork.bottom - height));
        SetWindowPos(window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    inline void CenterDialog(HWND dialog) {
        if (!(GetWindowLongPtrW(dialog, GWL_STYLE) & WS_CHILD)) {
            HWND owner = GetWindow(dialog, GW_OWNER);
            CenterWindowInWorkArea(dialog, owner ? GetAncestor(owner, GA_ROOTOWNER) : nullptr);
        }
    }
}
