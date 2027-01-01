#include "tab-strip.h"
#include "icon-button.h"
#include "drawing/panel.h"
#include "layout/child-layout.h"
#include "theme/theme.h"
#include <algorithm>
#include <commctrl.h>

namespace wtl {
    namespace {
        constexpr int GroupButtons = 3;
        constexpr int TabEndPadding = 6;
        constexpr int ButtonGap = 3;

        void DrawArrow(HDC dc, const RECT& button, bool right, bool enabled) {
            constexpr int ArrowWidth = 5;
            const int side = button.right - button.left;
            const int width = std::max(2, MulDiv(side, ArrowWidth, IconButton::RoundSize));
            const int left = button.left + (side - width + (right ? 1 : 0)) / 2;
            const auto& palette = Theme::Current();
            SetDCBrushColor(dc, enabled ? palette.foreground : palette.mutedForeground);

            // Mirror identical pixel columns for both directions. Each step
            // shortens the triangle by one pixel at the top and bottom.
            for (int i = 0; i < width; ++i) {
                const int x = left + (right ? i : width - i - 1);
                const int inset = side / 2 - width + i;
                const RECT column { x, inset, x + 1, side - inset };
                FillRect(dc, &column, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
            }
        }

        void DrawButtonBackground(
            HWND window, HDC dc, const RECT& button, bool hot, bool pressed, bool focused = false) {
            const auto& palette = Theme::Current();
            FillPanel(window, dc, button, palette.tabStrip);
            if (!hot && !pressed && !focused) {
                return;
            }

            const auto color = pressed ? palette.controlPressed : palette.controlHover;
            IconButton::DrawCircle(dc, button, color, CLR_INVALID, focused);
        }

        void DrawPager(HWND arrows, HDC dc, const RECT& bounds) {
            int first = 0, last = 0;
            SendMessageW(arrows, UDM_GETRANGE32, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
            const int position = static_cast<int>(SendMessageW(arrows, UDM_GETPOS32, 0, 0));
            POINT cursor {};
            GetCursorPos(&cursor);
            ScreenToClient(arrows, &cursor);

            const int middle = bounds.right / 2;
            for (bool right : { false, true }) {
                const RECT button { right ? middle : 0, 0, right ? bounds.right : middle, bounds.bottom };
                const bool enabled = IsWindowEnabled(arrows) && (right ? position < last : position > first);
                const bool hot = enabled && PtInRect(&button, cursor);
                const bool pressed = hot && GetCapture() == arrows;
                DrawButtonBackground(arrows, dc, button, hot, pressed);
                DrawArrow(dc, button, right, enabled);
            }
        }

        LRESULT CALLBACK PagerInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
            if (message == WM_WINDOWPOSCHANGING) {
                // The native tab control repositions its arrows after a resize or scroll.
                const int side = LOWORD(data);
                const int top = HIWORD(data);
                auto& pos = *reinterpret_cast<WINDOWPOS*>(l);
                RECT strip {};
                GetClientRect(GetParent(hwnd), &strip);
                pos.x = strip.right - 2 * side;
                pos.y = top;
                pos.cx = 2 * side;
                pos.cy = side;
                pos.flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
            }

            if (message == WM_ERASEBKGND) {
                return 1;
            }

            if (message == WM_PAINT || message == WM_PRINTCLIENT) {
                PAINTSTRUCT paint {};
                HDC dc = message == WM_PAINT ? BeginPaint(hwnd, &paint) : reinterpret_cast<HDC>(w);
                RECT bounds {};
                GetClientRect(hwnd, &bounds);
                PaintPanel(hwnd, dc, bounds, [&](HDC buffer) {
                    DrawPager(hwnd, buffer, bounds);
                });

                if (message == WM_PAINT) {
                    EndPaint(hwnd, &paint);
                }
                return 0;
            }

            if (message == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT tracking { sizeof(tracking), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tracking);
            }

            // Leave scrolling, capture and press-and-hold repeat to the native control.
            const auto result = DefSubclassProc(hwnd, message, w, l);
            if (message == WM_MOUSEMOVE || message == WM_MOUSELEAVE || message == WM_LBUTTONDOWN ||
                message == WM_CAPTURECHANGED || message == UDM_SETPOS32 || message == UDM_SETPOS)
            {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return result;
        }
    }

    HWND TabStrip::Pager() const {
        const auto arrows = FindWindowExW(window, nullptr, UPDOWN_CLASSW, nullptr);
        // Layout may have paused redraw on the parent while the pager is visible.
        return arrows && (GetWindowLongPtrW(arrows, GWL_STYLE) & WS_VISIBLE) ? arrows : nullptr;
    }

    int TabStrip::ButtonSize() const {
        return Scale(IconButton::RoundSize);
    }

    void TabStrip::DrawAddButton(const DRAWITEMSTRUCT& item) const {
        POINT cursor {};
        GetCursorPos(&cursor);
        ScreenToClient(item.hwndItem, &cursor);
        const auto& bounds = item.rcItem;
        const bool hot = PtInRect(&bounds, cursor) != FALSE;
        const bool focused = (item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT);
        PaintPanel(item.hwndItem, item.hDC, bounds, [&](HDC dc) {
            DrawButtonBackground(item.hwndItem, dc, bounds, hot, item.itemState & ODS_SELECTED, focused);
            IconButton::DrawPlus(dc, bounds);
        });
    }

    int TabStrip::PagerStart() const {
        RECT strip {};
        GetClientRect(window, &strip);
        return strip.right - GroupButtons * ButtonSize();
    }

    RECT TabStrip::SlideBounds() const {
        RECT view {};
        GetClientRect(window, &view);
        view.right = PagerStart() - Scale(ButtonGap);
        return view;
    }

    int TabStrip::ButtonTop(int height) const {
        const int inset = (paneEdge - ButtonSize()) / 2;
        return atBottom ? height - inset - ButtonSize() : inset;
    }

    void TabStrip::Arrange(ChildLayout& layout, HWND addButton, RECT area, bool bottom) {
        if (atBottom != bottom) {
            atBottom = bottom;
            this->slide.Stop();
            UpdatePager();
            Invalidate();
        }
        const int width = area.right - area.left;
        const int height = area.bottom - area.top;
        const int side = ButtonSize();
        const int padding = Scale(TabEndPadding);
        const int gap = Scale(ButtonGap);
        RECT first {};
        TabCtrl_GetItemRect(window, 0, &first);
        const int tabWidth = first.right - first.left;
        int row = tabWidth * static_cast<int>(items.size());
        const bool overflow = row + padding + gap + side > width;

        // Page by whole fixed-width tabs. Windows reserves only its standard
        // spinner width, which could leave a close button under the wider group.
        const int groupWidth = GroupButtons * side;
        if (overflow && tabWidth > 0) {
            const int available = std::max(0, width - padding - gap - groupWidth);
            row = (available / tabWidth) * tabWidth;
        }

        const int addLeft = row + padding + gap;
        const int stripWidth = overflow ? addLeft + groupWidth : row + padding;
        layout.Place(window, area.left, area.top, stripWidth, height, {}, HWND_BOTTOM);
        layout.Place(addButton, area.left + addLeft, area.top + ButtonTop(height), side, side, {}, HWND_TOP);
    }

    void TabStrip::UpdatePager() const {
        // The tab control creates the pager on demand. Size both halves to match the add button.
        if (HWND arrows = Pager()) {
            const int side = ButtonSize();
            RECT client {};
            GetClientRect(window, &client);
            const int top = ButtonTop(client.bottom);
            SetWindowSubclass(arrows, PagerInput, 1, MAKELONG(side, top));
            RECT bounds {};
            GetWindowRect(arrows, &bounds);
            MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&bounds), 2);
            const int left = PagerStart() + side;
            if (bounds.top != top || bounds.left != left || bounds.bottom - bounds.top != side ||
                bounds.right - bounds.left != 2 * side)
            {
                SetWindowPos(arrows, nullptr, left, top, 2 * side, side, SWP_NOACTIVATE | SWP_NOZORDER);
            }
            InvalidateRect(arrows, nullptr, FALSE);
        }
    }
}
