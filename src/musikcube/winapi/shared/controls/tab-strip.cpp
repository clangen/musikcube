#include "layout/display-scale.h"
#include "layout/measure.h"
#include "tab-strip.h"
#include "drawing/panel.h"
#include "drawing/icon-cache.h"
#include "theme/theme.h"
#include <commctrl.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <algorithm>

namespace wtl {
    namespace {
        constexpr UINT_PTR DragScrollTimer = 0x574C;
        constexpr UINT DragScrollIntervalMs = 240;
        constexpr UINT SlideDurationMs = 170;
        constexpr int TabInset = 9;
        constexpr int IconSize = 16;
        constexpr int IconGap = 4;
        constexpr int CloseGap = 3;

        Gdiplus::Color TabColor(COLORREF value, BYTE alpha = 255) {
            return Gdiplus::Color(alpha, GetRValue(value), GetGValue(value), GetBValue(value));
        }

        COLORREF InactiveTabColor(const Theme::Palette& palette) {
            // Use a third of the contrast between the strip and the selected tab.
            const auto strip = palette.tabStrip;
            const auto page = palette.tabSurface;
            return RGB((2 * GetRValue(strip) + GetRValue(page)) / 3, (2 * GetGValue(strip) + GetGValue(page)) / 3,
                (2 * GetBValue(strip) + GetBValue(page)) / 3);
        }
    }

    void TabStrip::Attach(HWND tabs, std::function<void(int)> onClose, std::function<void(int)> onSelect,
        std::function<void(int, int)> onMove, std::function<void(int)> onConfigure) {
        window = tabs;
        close = std::move(onClose);
        select = std::move(onSelect);
        move = std::move(onMove);
        configure = std::move(onConfigure);
        SetWindowSubclass(tabs, Input, 1, reinterpret_cast<DWORD_PTR>(this));
    }

    void TabStrip::SlidePage(int distance) {
        paging.Stop();
        if (!slide.Start(distance)) {
            return;
        }
        paging.Start(window, SlideDurationMs, Easing::Smooth, [this](double progress) {
            if (!slide.Advance(progress)) {
                StopPaging();
                InvalidateRect(window, nullptr, FALSE);
                return;
            }
            const RECT view = SlideBounds();
            InvalidateRect(window, &view, FALSE);
        });
    }

    void TabStrip::StopPaging() {
        paging.Stop();
        slide.Stop();
    }

    void TabStrip::Invalidate() {
        slide.Invalidate();
        InvalidateRect(window, nullptr, FALSE);
    }

    void TabStrip::SetItems(std::vector<Item> updated, int selected) {
        if (updated.size() != items.size()) {
            StopPaging();
        }

        // Keep native tab selection, keyboard navigation and overflow scrolling.
        // Updating labels in place also keeps the scroll position on a rename.
        // A background connection may finish while the pointer is down.
        // Keep the gesture intact when only the labels or icons changed.
        if (updated.size() != items.size() && pressed >= 0 && GetCapture() == window) {
            ReleaseCapture();
        }

        while (TabCtrl_GetItemCount(window) > static_cast<int>(updated.size())) {
            TabCtrl_DeleteItem(window, TabCtrl_GetItemCount(window) - 1);
        }

        for (int i = 0; i < static_cast<int>(updated.size()); ++i) {
            TCITEMW item {};
            item.mask = TCIF_TEXT;
            item.pszText = updated[i].text.data();

            if (i >= TabCtrl_GetItemCount(window)) {
                TabCtrl_InsertItem(window, i, &item);
            }
            else if (updated[i].text != items[i].text) {
                TabCtrl_SetItem(window, i, &item);
            }
        }

        items = std::move(updated);
        if (TabCtrl_GetCurSel(window) != selected) {
            TabCtrl_SetCurSel(window, selected);
        }
        UpdatePager();
        Invalidate();
    }

    int TabStrip::Scale(int logical) const {
        return DisplayScale::For(window, zoomPercent).Pixels(logical);
    }

    RECT TabStrip::CloseBounds(RECT tab) const {
        const int size = Scale(18);
        const int top = (tab.top + tab.bottom - size) / 2;
        const int right = tab.right - Scale(6);
        return { right - size, top, right, top + size };
    }

    int TabStrip::TabEnd() const {
        if (Pager()) {
            return PagerStart();
        }

        RECT bounds {};
        GetClientRect(window, &bounds);
        return bounds.right;
    }

    int TabStrip::Hit(POINT point, int offset) const {
        // Windows still hit-tests the next tab behind the wider button group.
        TCHITTESTINFO hit { { point.x - slide.Offset(), point.y - offset } };
        const int index = TabCtrl_HitTest(window, &hit);
        RECT tab {};
        if (index < 0 || !TabCtrl_GetItemRect(window, index, &tab)) {
            return -1;
        }
        OffsetRect(&tab, slide.Offset(), 0);
        return tab.left >= 0 && tab.right <= TabEnd() ? index : -1;
    }

    int TabStrip::DropTarget(POINT point) const {
        RECT bounds {};
        GetClientRect(window, &bounds);
        // Allow small overshoots while dropping at either end of the strip.
        InflateRect(&bounds, Scale(12), Scale(8));
        if (!PtInRect(&bounds, point)) {
            return -1;
        }

        const int end = TabEnd();
        int last = -1;
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            RECT tab {};
            if (TabCtrl_GetItemRect(window, i, &tab) && tab.left >= 0) {
                if (tab.right > end) {
                    break;
                }

                last = i;
                if (point.x < tab.right) {
                    break;
                }
            }
        }

        return last;
    }

    void TabStrip::ScrollDuringDrag() {
        HWND arrows = Pager();
        if (!arrows || target < 0) {
            return;
        }

        const int margin = Scale(20);
        const int direction = pointer.x < margin ? -1 : pointer.x >= PagerStart() - margin ? 1 : 0;
        if (!direction) {
            return;
        }

        // Scroll without selecting any of the tabs passing under the pointer.
        const int position = static_cast<int>(SendMessageW(arrows, UDM_GETPOS32, 0, 0));
        int first = 0, last = 0;
        SendMessageW(arrows, UDM_GETRANGE32, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
        const int next = std::clamp(position + direction, first, last);
        if (next != position) {
            SendMessageW(arrows, UDM_SETPOS32, 0, next);
            SendMessageW(window, WM_HSCROLL, MAKEWPARAM(SB_THUMBPOSITION, next), reinterpret_cast<LPARAM>(arrows));
            target = DropTarget(pointer);
            InvalidateRect(window, nullptr, FALSE);
        }
    }

    int TabStrip::CloseAt(POINT point, int offset, Press gesture) const {
        const int index = Hit(point, offset);
        if (index < 0 || static_cast<size_t>(index) >= items.size() || !items[index].closable) {
            return -1;
        }

        if (gesture == Press::MiddleButton) {
            return index;
        }

        RECT tab {};
        if (!TabCtrl_GetItemRect(window, index, &tab)) {
            return -1;
        }

        OffsetRect(&tab, slide.Offset(), offset);
        const auto button = CloseBounds(tab);
        return PtInRect(&button, point) ? index : -1;
    }

    void TabStrip::SetMetrics(int zoom, int edge) {
        zoomPercent = zoom;
        paneEdge = edge;
    }

    bool TabStrip::FitItems() {
        /* the pager scrolls by whole tabs, so all titles share one width.
        leave room for other tabs even when a server name is very long. */
        constexpr int MinimumWidth = 72, MaximumWidth = 210, TabHeight = 27;
        const TextMetrics metrics(this->window);
        int width = Scale(MinimumWidth);
        for (const auto& item : this->items) {
            const int end = item.closable ? Scale(CloseGap) - CloseBounds({}).left : Scale(TabInset);
            const int icon = item.icon.empty() ? 0 : Scale(IconSize) + Scale(IconGap);
            width = std::max(width, Scale(TabInset) + icon + metrics.Width(item.text) + end);
        }

        width = std::min(width, Scale(MaximumWidth));
        const auto previous = TabCtrl_SetItemSize(this->window, width, Scale(TabHeight));
        return LOWORD(previous) != width;
    }

    RECT TabStrip::PaintBackground(HDC dc, const RECT& bounds) const {
        const auto& palette = Theme::Current();
        FillPanel(window, dc, bounds, palette.tabStrip);

        RECT surface = bounds;
        const int edge = atBottom ? bounds.bottom - paneEdge : bounds.top + paneEdge;
        if (atBottom) {
            surface.bottom = edge;
        }
        else {
            surface.top = edge;
        }
        const int line = atBottom ? edge : edge - 1;
        RECT seam { bounds.left, line, bounds.right, line + 1 };

        // The curved outline blends into this line. Keep its alpha opaque
        // while drawing, before the acrylic panel is composited.
        Gdiplus::Graphics graphics(dc);
        const auto fill = [&](RECT r, COLORREF c) {
            Gdiplus::SolidBrush color(TabColor(c));
            graphics.FillRectangle(&color, r.left, r.top, r.right - r.left, r.bottom - r.top);
        };
        fill(seam, palette.tabEdge);
        fill(surface, palette.tabSurface);
        return seam;
    }

    LRESULT CALLBACK TabStrip::Input(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<TabStrip*>(data);
        auto scale = [&](int logical) {
            return self.Scale(logical);
        };

        if (message == TCM_GETITEMRECT) {
            return DefSubclassProc(hwnd, message, w, l);
        }

        if (message == WM_NOTIFY) {
            auto* info = reinterpret_cast<NMTTDISPINFOW*>(l);
            if (info->hdr.code == TTN_GETDISPINFOW && info->hdr.hwndFrom == TabCtrl_GetToolTips(hwnd) &&
                info->hdr.idFrom < self.items.size())
            {
                info->lpszText = self.items[info->hdr.idFrom].text.data();
                return 0;
            }
        }

        if (message == WM_NCDESTROY) {
            self.StopPaging();
            return DefSubclassProc(hwnd, message, w, l);
        }

        RECT firstTab {};
        int offset = 0;
        if (TabCtrl_GetItemRect(hwnd, 0, &firstTab)) {
            offset = self.paneEdge + 1 - firstTab.bottom;
            if (self.atBottom) {
                RECT client {};
                GetClientRect(hwnd, &client);
                offset = client.bottom - self.paneEdge - 1 - firstTab.top;
            }
        }

        if (message == WM_ERASEBKGND) {
            return 1;
        }

        if (message == WM_HSCROLL && LOWORD(w) != SB_ENDSCROLL && !self.dragging && IsWindowVisible(hwnd)) {
            // Let Windows choose the destination without flashing its native scroll blit.
            DefSubclassProc(hwnd, WM_SETREDRAW, FALSE, 0);
            const auto result = DefSubclassProc(hwnd, message, w, l);
            DefSubclassProc(hwnd, WM_SETREDRAW, TRUE, 0);
            RECT after {};
            if (TabCtrl_GetItemRect(hwnd, 0, &after) && after.left != firstTab.left) {
                self.SlidePage(firstTab.left - after.left);
            }
            RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            return result;
        }

        const POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        if (message == WM_RBUTTONDOWN) {
            return 0;
        }

        if (message == WM_RBUTTONUP) {
            const int index = self.Hit(point, offset);
            if (index >= 0 && self.configure) {
                self.configure(index);
            }
            return 0;
        }

        // Wait until release to select. A drag or a close on a background
        // tab must never activate it or start a connection attempt.
        const bool middleDown = message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK;
        if (middleDown || message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
            if (self.pressed >= 0) {
                return 0;
            }

            self.origin = point;
            self.gesture = middleDown ? Press::MiddleButton : Press::CloseButton;
            self.pressed = self.CloseAt(point, offset, self.gesture);
            if (!middleDown && self.pressed < 0) {
                self.gesture = Press::Tab;
                self.pressed = self.Hit(point, offset);
            }

            if (self.pressed >= 0) {
                SetFocus(hwnd);
                SetCapture(hwnd);
            }
            return 0;
        }

        if (message == WM_TIMER && w == DragScrollTimer) {
            self.ScrollDuringDrag();
            return 0;
        }

        if (message == WM_CAPTURECHANGED) {
            KillTimer(hwnd, DragScrollTimer);
            self.pressed = self.target = -1;
            self.dragging = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }

        if (self.pressed >= 0 && GetCapture() == hwnd) {
            if (message == WM_CANCELMODE || (message == WM_KEYDOWN && w == VK_ESCAPE)) {
                ReleaseCapture();
                return 0;
            }

            if (message == WM_MOUSEMOVE && self.gesture == Press::Tab) {
                const UINT dpi = GetDpiForWindow(hwnd);
                if (self.dragging || std::abs(point.x - self.origin.x) >= GetSystemMetricsForDpi(SM_CXDRAG, dpi) ||
                    std::abs(point.y - self.origin.y) >= GetSystemMetricsForDpi(SM_CYDRAG, dpi))
                {
                    if (!self.dragging) {
                        self.StopPaging();
                        self.dragging = true;
                        SetTimer(hwnd, DragScrollTimer, DragScrollIntervalMs, nullptr);
                    }

                    self.pointer = point;
                    self.target = self.DropTarget(point);
                    SetCursor(LoadCursor(nullptr, self.target < 0 ? IDC_NO : IDC_SIZEWE));
                    InvalidateRect(hwnd, nullptr, FALSE);
                    return 0;
                }
            }

            const Press gesture = self.gesture;
            if (message == (gesture == Press::MiddleButton ? WM_MBUTTONUP : WM_LBUTTONUP)) {
                const int pressed = self.pressed;
                const bool dragged = self.dragging;
                ReleaseCapture();

                if (dragged) {
                    const int target = self.DropTarget(point);
                    if (target >= 0 && pressed != target && self.move) {
                        self.move(pressed, target);
                    }
                }
                else if (gesture != Press::Tab) {
                    if (self.close && pressed == self.CloseAt(point, offset, gesture)) {
                        self.close(pressed);
                    }
                }
                else if (pressed == self.Hit(point, offset) && self.select) {
                    self.select(pressed);
                }
                return 0;
            }
        }

        if (message == WM_LBUTTONUP || message == WM_MBUTTONUP) {
            return 0;
        }

        if (message == WM_MOUSEMOVE) {
            l = MAKELPARAM(point.x, point.y - offset);
            TRACKMOUSEEVENT tracking { sizeof(tracking), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tracking);
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }

        // A batched resize can defer native pager layout until redraw resumes.
        const bool layoutChanged = message == WM_SIZE || message == TCM_SETITEMSIZE || message == TCM_SETCURSEL ||
            (message == WM_SETREDRAW && w);
        if (layoutChanged || message == WM_MOUSELEAVE || message == WM_THEMECHANGED || message == WM_SETFONT ||
            message == WM_ENABLE)
        {
            if (layoutChanged || message == WM_THEMECHANGED) {
                self.StopPaging();
            }
            else if (message != WM_MOUSELEAVE) {
                self.slide.Invalidate();
            }
            LRESULT result = DefSubclassProc(hwnd, message, w, l);
            if (layoutChanged) {
                self.UpdatePager();

                // A wider row can clamp the native scroll position without
                // moving the tabs. Fill empty slots from the previous page.
                if (HWND arrows = self.Pager()) {
                    RECT last {};
                    const int index = TabCtrl_GetItemCount(hwnd) - 1;
                    if (index >= 0 && TabCtrl_GetItemRect(hwnd, index, &last) &&
                        self.PagerStart() - last.right >= last.right - last.left)
                    {
                        const auto position = SendMessageW(arrows, UDM_GETPOS32, 0, 0);
                        DefSubclassProc(
                            hwnd, WM_HSCROLL, MAKEWPARAM(SB_THUMBPOSITION, position), reinterpret_cast<LPARAM>(arrows));
                    }
                }
            }

            ::InvalidateRect(hwnd, nullptr, FALSE);

            return result;
        }

        if (message == WM_PAINT || message == WM_PRINTCLIENT) {
            PAINTSTRUCT ps {};
            HDC output = message == WM_PAINT ? ::BeginPaint(hwnd, &ps) : reinterpret_cast<HDC>(w);
            RECT client {};
            ::GetClientRect(hwnd, &client);

            const auto drawRow = [&](HDC dc, const RECT& bounds) {
                const auto& palette = Theme::Current();
                const COLORREF page = palette.tabSurface;
                const COLORREF hover = palette.tabHover;
                const COLORREF inactive = InactiveTabColor(palette);
                HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
                SelectObject(dc, brush);
                const RECT seam = self.PaintBackground(dc, bounds);

                // Recompute hover once the slide settles under the pointer.
                const bool moving = self.slide.Offset() != 0;
                POINT cursor { -1, -1 };
                if (!moving) {
                    GetCursorPos(&cursor);
                    ::ScreenToClient(hwnd, &cursor);
                }

                const int tabEnd = self.TabEnd();
                SetBkMode(dc, TRANSPARENT);
                SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0)));
                int selected = TabCtrl_GetCurSel(hwnd);
                int count = TabCtrl_GetItemCount(hwnd);

                for (int order = 0; order < count; ++order) {
                    int i = selected >= 0 && order >= selected ? (order == count - 1 ? selected : order + 1) : order;
                    RECT rect {};

                    if (!TabCtrl_GetItemRect(hwnd, i, &rect)) {
                        continue;
                    }

                    OffsetRect(&rect, 0, offset);
                    if ((!moving && (rect.left < 0 || rect.right > tabEnd)) || !RectVisible(dc, &rect)) {
                        continue;
                    }

                    const bool active = i == selected;
                    const bool hot = (self.atBottom ? cursor.y >= seam.bottom : cursor.y < seam.top) &&
                        PtInRect(&rect, cursor) != FALSE;
                    const auto background = active ? page : hot ? hover : inactive;

                    {
                        RECT body = rect;
                        InflateRect(&body, -scale(1), 0);
                        const int radius = scale(10);
                        const int foot = scale(4);
                        // Construct a top tab, then reflect only its outline.
                        // The text, icons, hit tests and close button use rect.
                        const int base = active ? self.paneEdge : self.paneEdge - 1;
                        const auto y = [&](int line) {
                            return self.atBottom ? bounds.bottom - 1 - line : line;
                        };
                        if (self.atBottom) {
                            body.top = bounds.bottom - rect.bottom;
                        }

                        // Draw the filled outline with antialiasing, including the outward lower corners.
                        {
                            Gdiplus::Graphics graphics(dc);
                            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

                            if (!active) {
                                const int top = self.atBottom ? seam.bottom : bounds.top;
                                const int bottom = self.atBottom ? bounds.bottom : seam.top;
                                graphics.SetClip(
                                    Gdiplus::Rect(bounds.left, top, bounds.right - bounds.left, bottom - top));
                            }

                            Gdiplus::GraphicsPath path;
                            path.StartFigure();
                            path.AddBezier(body.left - foot, base, body.left, base, body.left, base - foot, body.left,
                                base - foot);
                            path.AddLine(body.left, base - foot, body.left, body.top + radius);
                            path.AddBezier(body.left, body.top + radius, body.left, body.top + radius / 2,
                                body.left + radius / 2, body.top, body.left + radius, body.top);
                            path.AddLine(body.left + radius, body.top, body.right - radius, body.top);
                            path.AddBezier(body.right - radius, body.top, body.right - radius / 2, body.top, body.right,
                                body.top + radius / 2, body.right, body.top + radius);
                            path.AddLine(body.right, body.top + radius, body.right, base - foot);
                            path.AddBezier(body.right, base - foot, body.right, base - foot, body.right, base,
                                body.right + foot, base);
                            // FillPath closes the shape implicitly. Keep the stroke
                            // open so the two ends meet the strip without a miter.
                            if (self.atBottom) {
                                Gdiplus::Matrix mirror(1, 0, 0, -1, 0, static_cast<float>(bounds.bottom - 1));
                                path.Transform(&mirror);
                            }
                            Gdiplus::SolidBrush fill(TabColor(background));
                            graphics.FillPath(&fill, &path);

                            if (active) {
                                Gdiplus::Pen outline(TabColor(palette.tabOutline), 1.0f);
                                graphics.DrawPath(&outline, &path);
                            }
                        }

                        if (active) {
                            // Join the selected tab to the content strip.
                            RECT join { body.left - foot, y(base), body.right + foot + 1, y(base) + 1 };
                            SetDCBrushColor(dc, page);
                            FillRect(dc, &join, brush);
                        }
                    }

                    if (static_cast<size_t>(i) >= self.items.size()) {
                        continue;
                    }

                    const auto& item = self.items[i];
                    const auto foreground = item.muted && !hot ? palette.mutedForeground : palette.foreground;
                    SetTextColor(dc, ::IsWindowEnabled(hwnd) ? foreground : GetSysColor(COLOR_GRAYTEXT));
                    const auto* label = item.text.c_str();
                    UINT textFlags = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
                    RECT textRect = rect;
                    textRect.left += scale(TabInset);
                    textRect.right -= scale(TabInset);

                    if (item.closable) {
                        RECT button = self.CloseBounds(rect);
                        if (PtInRect(&button, cursor)) {
                            SetDCBrushColor(dc, palette.controlHover);
                            FillRect(dc, &button, brush);
                        }

                        // Keep the full hit target around the smaller, heavier cross.
                        constexpr int CloseArm = 3;
                        constexpr float CloseWeight = 1.75f;
                        const int x = (button.left + button.right) / 2;
                        const int y = (button.top + button.bottom) / 2;
                        const int arm = scale(CloseArm);
                        Gdiplus::Graphics graphics(dc);
                        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                        const auto color = palette.foreground;
                        Gdiplus::Pen stroke(TabColor(color), CloseWeight * arm / CloseArm);
                        graphics.DrawLine(&stroke, x - arm, y - arm, x + arm, y + arm);
                        graphics.DrawLine(&stroke, x - arm, y + arm, x + arm, y - arm);
                        textRect.right = button.left - scale(CloseGap);
                    }

                    const int size = scale(IconSize);
                    HICON icon = item.icon.empty() ? nullptr : LoadThemedIcon(item.icon.c_str(), size, active);
                    if (icon) {
                        SIZE textSize {};
                        GetTextExtentPoint32W(dc, label, lstrlenW(label), &textSize);
                        const int gap = scale(IconGap);
                        const int x =
                            std::max(textRect.left, (textRect.left + textRect.right - size - gap - textSize.cx) / 2);
                        const int y = (rect.top + rect.bottom - size) / 2;
                        DrawIconEx(dc, x, y, icon, size, size, 0, nullptr, DI_NORMAL);

                        // Keep the muted state distinguishable without relying on color.
                        if (item.muted) {
                            Gdiplus::Graphics graphics(dc);
                            graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                            Gdiplus::SolidBrush fade(TabColor(background, 90));
                            graphics.FillRectangle(&fade, x, y, size, size);
                            auto slash = [&](COLORREF color, float width) {
                                Gdiplus::Pen pen(TabColor(color), width * size / 16.0f);
                                pen.SetLineCap(Gdiplus::LineCapRound, Gdiplus::LineCapRound, Gdiplus::DashCapRound);
                                const int inset = scale(2);
                                graphics.DrawLine(&pen, x + inset, y + inset, x + size - inset, y + size - inset);
                            };

                            slash(background, 3.5f);
                            slash(Theme::IsDark() ? RGB(255, 69, 58) : RGB(255, 59, 48), 1.75f);
                        }

                        textRect.left = x + size + gap;
                        textFlags = (textFlags & ~DT_CENTER) | DT_LEFT;
                    }

                    DrawTextW(dc, label, -1, &textRect, textFlags);
                }

                RECT destination {};
                if (self.dragging && self.target >= 0 && self.target != self.pressed &&
                    TabCtrl_GetItemRect(hwnd, self.target, &destination))
                {
                    const int edgeX = self.target < self.pressed ? destination.left : destination.right;
                    const int stroke = scale(1);
                    RECT marker { edgeX - stroke, self.atBottom ? seam.bottom : scale(3), edgeX + stroke,
                        self.atBottom ? bounds.bottom - scale(3) : seam.top };
                    SetDCBrushColor(dc, palette.accent);
                    FillRect(dc, &marker, brush);
                }
            };

            PaintPanel(hwnd, output, client, [&](HDC buffer) {
                bool copied = false;
                if (self.slide.Offset()) {
                    // Only the tab row moves. The add button and arrows sit on a
                    // stationary strip, even when the entire control is repainted.
                    const RECT view = self.SlideBounds();
                    copied = self.slide.Paint(buffer, view, drawRow);
                    if (copied) {
                        const RECT tools { view.right, client.top, client.right, client.bottom };
                        if (RectVisible(buffer, &tools)) {
                            const auto previous = GetDCBrushColor(buffer);
                            self.PaintBackground(buffer, tools);
                            SetDCBrushColor(buffer, previous);
                        }
                    }
                    else {
                        self.StopPaging();
                    }
                }

                if (!copied) {
                    drawRow(buffer, client);
                }
            });

            if (message == WM_PAINT) {
                ::EndPaint(hwnd, &ps);
            }

            return 0;
        }

        return DefSubclassProc(hwnd, message, w, l);
    }
}
