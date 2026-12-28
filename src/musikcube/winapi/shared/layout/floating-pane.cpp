#include "floating-pane.h"
#include "window-placement.h"
#include "display-scale.h"
#include "controls/label.h"
#include "theme/theme.h"
#include <commctrl.h>
#include <algorithm>

namespace wtl {
    RECT FloatingPane::VisibleBounds(const std::vector<HWND>& controls) {
        RECT bounds {};
        for (HWND child : controls) {
            if (child && IsWindowVisible(child)) {
                RECT r {};
                GetWindowRect(child, &r);
                UnionRect(&bounds, &bounds, &r);
            }
        }
        return bounds;
    }

    SIZE FloatingPane::ContentSize(int zoomPercent) const {
        RECT bounds {};
        GetClientRect(window, &bounds);
        const auto dpi = DisplayScale::For(window, zoomPercent);
        const int header = heading ? scale(HeaderHeight) : 0;
        return { dpi.Logical(bounds.right), dpi.Logical(std::max(0L, bounds.bottom - header)) };
    }

    bool FloatingPane::Create(HWND parent, POINT position, const wchar_t* title, const std::vector<HWND>& controls,
        bool addHeading, int zoomPercent) {
        const RECT bounds = VisibleBounds(controls);
        if (window || IsRectEmpty(&bounds)) {
            return false;
        }
        owner = parent;
        const auto dpi = DisplayScale::For(owner, zoomPercent);
        if (!scale) {
            scale = [this, zoomPercent](int value) {
                return DisplayScale::For(window, zoomPercent).Pixels(value);
            };
        }
        if (!font) {
            font = [parent] {
                return reinterpret_cast<HFONT>(SendMessageW(parent, WM_GETFONT, 0, 0));
            };
        }
        const int extra = addHeading ? dpi.Pixels(HeaderHeight) : 0;
        initial = { std::max<LONG>(dpi.Pixels(180), bounds.right - bounds.left),
            std::max<LONG>(dpi.Pixels(70), bounds.bottom - bounds.top) + extra };

        WNDCLASSW wc {};
        wc.lpfnWndProc = WindowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WtlFloatingPane";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        ClientToScreen(owner, &position);
        constexpr DWORD style = WS_POPUP | WS_THICKFRAME | WS_CLIPCHILDREN;
        RECT outer { 0, 0, initial.cx, initial.cy };
        AdjustWindowRectExForDpi(&outer, style, FALSE, WS_EX_TOOLWINDOW, GetDpiForWindow(owner));
        if (!CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, title, style, position.x - dpi.Pixels(40),
                position.y - dpi.Pixels(20), outer.right - outer.left, outer.bottom - outer.top, owner, nullptr,
                wc.hInstance, this))
        {
            window = nullptr;
            return false;
        }
        Theme::ApplyCaption(window);
        if (addHeading) {
            heading = CreateWindowExW(0, L"STATIC", title, WS_CHILD | WS_VISIBLE | SS_NOTIFY, 0, 0, initial.cx, extra,
                window, nullptr, wc.hInstance, nullptr);
            if (!heading) {
                Detach();
                return false;
            }
            AttachHeading();
        }

        // SetParent removes the native surface before the dock can lay out
        // its other panes. Leave a painted copy underneath until then.
        ChildLayout::Snapshot(owner, bounds);
        for (HWND child : controls) {
            if (!child) {
                continue;
            }
            RECT r {};
            GetWindowRect(child, &r);
            OffsetRect(&r, -bounds.left, extra - bounds.top);
            if (!SetParent(child, window)) {
                Detach();
                return false;
            }
            children.emplace_back(child, r);
            SetWindowPos(
                child, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return true;
    }

    void FloatingPane::Detach() {
        for (const auto& child : children) {
            SetParent(child.first, owner);
        }
        children.clear();
        DestroyWindow(window);
        window = heading = nullptr;
    }

    void FloatingPane::RefreshLayout() {
        RECT bounds {};
        GetClientRect(window, &bounds);
        if (clientHeight && bounds.bottom != clientHeight(bounds.right)) {
            // Reapply the height constraint when zoom changes without a resize.
            RECT outer {};
            GetWindowRect(window, &outer);
            SetWindowPos(window, nullptr, 0, 0, outer.right - outer.left, outer.bottom - outer.top,
                SWP_NOMOVE | SWP_NOACTIVATE | SWP_NOZORDER);
            GetClientRect(window, &bounds);
        }

        Arrange(bounds.right, bounds.bottom);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    }

    void FloatingPane::Arrange(int width, int height) {
        ChildLayout layout(window);
        const int headerHeight = scale(HeaderHeight);

        if (heading) {
            layout.Place(heading, 0, 0, width, headerHeight);
        }

        if (arrangeContent && !children.empty()) {
            arrangeContent(layout, headerHeight);
        }
        else if (heading && children.size() == 1) {
            layout.Place(children.front().first, 0, headerHeight, width, std::max(0, height - headerHeight));
        }
        else if (fixedHeadingHeight && children.size() == 2) {
            const int top = std::min(height, scale(fixedHeadingHeight));
            layout.Place(children[0].first, 0, 0, width, top);
            layout.Place(children[1].first, 0, top, width, height - top);
        }
        else {
            // Scale edges from the original bounds. Repeated scaling from the
            // previous frame would accumulate rounding errors as the user drags.
            for (const auto& [child, rect] : children) {
                int left = MulDiv(rect.left, width, initial.cx);
                int top = MulDiv(rect.top, height, initial.cy);
                int right = MulDiv(rect.right, width, initial.cx);
                int bottom = MulDiv(rect.bottom, height, initial.cy);

                layout.Place(child, left, top, right - left, bottom - top);
            }
        }

        layout.Apply();
    }

    LRESULT CALLBACK FloatingPane::WindowProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
        auto* pane = reinterpret_cast<FloatingPane*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));

        if (message == WM_NCCREATE) {
            pane = static_cast<FloatingPane*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            pane->window = hwnd;
            ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pane));
        }

        if (!pane) {
            return ::DefWindowProcW(hwnd, message, w, l);
        }

        if (message == WM_CREATE && !pane->frame.Attach(hwnd)) {
            return -1;
        }

        if (message == WM_PRINTCLIENT) {
            RECT bounds {};
            ::GetClientRect(hwnd, &bounds);
            SetDCBrushColor((HDC) w, Theme::Current().background);
            FillRect((HDC) w, &bounds, (HBRUSH) GetStockObject(DC_BRUSH));

            return TRUE;
        }

        if (message == WM_GETMINMAXINFO && pane->minimumClient) {
            const auto size = pane->minimumClient();
            RECT area { 0, 0, size.cx, size.cy };
            AdjustWindowRectExForDpi(&area, GetWindowLongW(hwnd, GWL_STYLE), FALSE, GetWindowLongW(hwnd, GWL_EXSTYLE),
                GetDpiForWindow(hwnd));
            auto& minimum = reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize;
            minimum.x = std::max(minimum.x, area.right - area.left);
            minimum.y = std::max(minimum.y, area.bottom - area.top);
            return 0;
        }

        if (message == WM_NCHITTEST && pane->clientHeight) {
            const auto hit = DefWindowProcW(hwnd, message, w, l);
            switch (hit) {
                case HTTOP:
                case HTBOTTOM:
                    return HTBORDER;
                case HTTOPLEFT:
                case HTBOTTOMLEFT:
                    return HTLEFT;
                case HTTOPRIGHT:
                case HTBOTTOMRIGHT:
                    return HTRIGHT;
                default:
                    return hit;
            }
        }

        if (message == WM_WINDOWPOSCHANGING && pane->clientHeight) {
            auto& position = *reinterpret_cast<WINDOWPOS*>(l);
            if (!(position.flags & SWP_NOSIZE)) {
                RECT border {};
                AdjustWindowRectExForDpi(&border, GetWindowLongW(hwnd, GWL_STYLE), FALSE,
                    GetWindowLongW(hwnd, GWL_EXSTYLE), GetDpiForWindow(hwnd));
                const int width = std::max(0L, position.cx - (border.right - border.left));
                position.cy = pane->clientHeight(width) + border.bottom - border.top;
            }
        }

        if (message == WM_DPICHANGED) {
            if (pane->dpiChanged) {
                pane->dpiChanged();
            }
            ApplyDpiBounds(hwnd, l);
            pane->RefreshLayout();
            return 0;
        }

        if (message == WM_SIZE && pane->initial.cx && pane->initial.cy) {
            pane->Arrange(LOWORD(l), HIWORD(l));
            return 0;
        }

        if (message == WM_MOVING) {
            pane->moving = true;
            POINT point {};
            GetCursorPos(&point);
            ::ScreenToClient(pane->owner, &point);
            SendMessageW(pane->owner, pane->movingMessage, pane->index, MAKELPARAM(point.x, point.y));
        }

        if (message == WM_EXITSIZEMOVE && pane->moving) {
            pane->moving = false;
            ::PostMessageW(pane->owner, pane->movedMessage, pane->index, 0);
        }

        if (message == WM_CLOSE) {
            // Closing may immediately destroy both the window and its pane state.
            return SendMessageW(pane->owner, pane->closeMessage, pane->index, 0);
        }

        switch (message) {
            case WM_COMMAND:
            case WM_NOTIFY:
            case WM_DRAWITEM:
            case WM_MEASUREITEM:
            case WM_CTLCOLORSTATIC:
            case WM_CTLCOLORLISTBOX:
            case WM_CTLCOLOREDIT:
            case WM_HSCROLL:
            case WM_VSCROLL:
            case WM_CONTEXTMENU:
                return SendMessageW(pane->owner, message, w, l);
        }

        return ::DefWindowProcW(hwnd, message, w, l);
    }

    void FloatingPane::AttachHeading() {
        SetWindowSubclass(heading, HeadingInput, 1, reinterpret_cast<DWORD_PTR>(this));
        Label::Attach(heading, [this](HWND hwnd, HDC dc, RECT bounds) {
            SetDCBrushColor(dc, Theme::Current().heading);
            FillRect(dc, &bounds, (HBRUSH) GetStockObject(DC_BRUSH));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, Theme::Current().headingText);
            SelectObject(dc, font());
            wchar_t title[80] {};
            ::GetWindowTextW(hwnd, title, 80);
            RECT text = bounds;
            text.left += scale(6);
            DrawTextW(dc, title, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        });
    }

    LRESULT CALLBACK FloatingPane::HeadingInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        if (message == WM_LBUTTONDOWN) {
            auto* pane = reinterpret_cast<FloatingPane*>(data);
            ReleaseCapture();
            POINT point {};
            GetCursorPos(&point);
            ::SendMessageW(pane->window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(point.x, point.y));
            return 0;
        }

        return DefSubclassProc(hwnd, message, w, l);
    }
}
