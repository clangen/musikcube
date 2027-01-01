#include "icon-button.h"
#include "drawing/panel.h"
#include "drawing/rounded.h"
#include "drawing/control-style.h"
#include "theme/theme.h"
#include <algorithm>
#include <commctrl.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>

namespace wtl {
    namespace {
        bool Contains(HWND window, IconButton::Surface surface, const RECT& bounds, POINT point) {
            if (!PtInRect(&bounds, point)) {
                return false;
            }
            if (surface != IconButton::Surface::TabStrip || !HasBackdrop(window)) {
                return true;
            }

            /* measure from the pixel center to the nearest rounded corner. */
            const float radius = std::min({ PanelHighlightRadius(window), (bounds.right - bounds.left) * 0.5f,
                (bounds.bottom - bounds.top) * 0.5f });
            const float dx = std::max(0.f, radius - 0.5f - std::min(point.x - bounds.left, bounds.right - 1 - point.x));
            const float dy = std::max(0.f, radius - 0.5f - std::min(point.y - bounds.top, bounds.bottom - 1 - point.y));
            return dx * dx + dy * dy <= radius * radius;
        }

        LRESULT CALLBACK IconButtonInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
            if (message == WM_NCHITTEST && static_cast<IconButton::Surface>(data) == IconButton::Surface::TabStrip) {
                POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
                ScreenToClient(hwnd, &point);
                RECT bounds {};
                GetClientRect(hwnd, &bounds);
                if (!Contains(hwnd, IconButton::Surface::TabStrip, bounds, point)) {
                    return HTTRANSPARENT;
                }
            }

            if (message == WM_ERASEBKGND) {
                return 1;
            }

            if (message == WM_PAINT || message == WM_PRINTCLIENT) {
                PAINTSTRUCT paint {};
                const HDC dc = message == WM_PAINT ? ::BeginPaint(hwnd, &paint) : reinterpret_cast<HDC>(w);
                RECT bounds {};
                ::GetClientRect(hwnd, &bounds);
                UINT state = (::SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED) ? ODS_SELECTED : 0;

                if (::GetFocus() == hwnd) {
                    state |= ODS_FOCUS;
                }

                if (::SendMessageW(hwnd, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) {
                    state |= ODS_NOFOCUSRECT;
                }

                // Let the owner supply the highlight and icon size for both screen and preview.
                const auto id = static_cast<UINT>(GetDlgCtrlID(hwnd));
                DRAWITEMSTRUCT item { ODT_BUTTON, id, 0, ODA_DRAWENTIRE, state, hwnd, dc, bounds, 0 };
                SendMessageW(GetParent(hwnd), WM_DRAWITEM, id, reinterpret_cast<LPARAM>(&item));

                if (message == WM_PAINT) {
                    ::EndPaint(hwnd, &paint);
                }

                return 0;
            }

            if (message == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT tracking { sizeof(tracking), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tracking);
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }
            else if (message == WM_MOUSELEAVE || message == WM_ENABLE || message == WM_SETFOCUS ||
                message == WM_KILLFOCUS)
            {
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }

            return DefSubclassProc(hwnd, message, w, l);
        }

    }

    bool IconButton::Attach(HWND button, Surface surface) {
        wchar_t name[32] {};
        return GetClassNameW(button, name, 32) && !lstrcmpiW(name, WC_BUTTONW) &&
            SetWindowSubclass(button, IconButtonInput, 1, static_cast<DWORD_PTR>(surface));
    }

    void IconButton::DrawCircle(
        HDC dc, const RECT& button, COLORREF color, COLORREF background, bool focused, double opacity) {
        Gdiplus::Graphics graphics(dc);
        const Gdiplus::Rect circle(button.left, button.top, button.right - button.left, button.bottom - button.top);
        if (background != CLR_INVALID) {
            // GDI clears alpha on solid fills. Restore the opaque surface before
            // blending the edge so acrylic cannot show through the circle's rim.
            Gdiplus::SolidBrush base(
                Gdiplus::Color(GetRValue(background), GetGValue(background), GetBValue(background)));
            graphics.FillRectangle(&base, circle);
        }
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        Gdiplus::SolidBrush fill(Tint(color, static_cast<BYTE>(255 * opacity + 0.5)));
        graphics.FillEllipse(&fill, circle);

        if (focused) {
            const auto accent = Theme::Current().accent;
            Gdiplus::Pen outline(Gdiplus::Color(GetRValue(accent), GetGValue(accent), GetBValue(accent)));
            graphics.DrawEllipse(&outline, circle);
        }
    }

    // Center whole-pixel strokes instead of scaling a bitmap between icon sizes.
    void IconButton::DrawPlus(HDC dc, const RECT& button) {
        constexpr int PlusSize = 10;
        constexpr int StrokeWidth = 2;
        const int side = button.right - button.left;
        const int inset = MulDiv(side, RoundSize - PlusSize, 2 * RoundSize);
        const int stroke = std::max(1, MulDiv(side, StrokeWidth, RoundSize));
        const int x = button.left + (side - stroke) / 2;
        const int y = button.top + (side - stroke) / 2;
        const RECT horizontal { button.left + inset, y, button.right - inset, y + stroke };
        const RECT vertical { x, button.top + inset, x + stroke, button.bottom - inset };
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, Theme::Current().foreground);
        FillRect(dc, &horizontal, brush);
        FillRect(dc, &vertical, brush);
    }

    void IconButton::Draw(const DRAWITEMSTRUCT& item, int iconSize, bool highlighted) {
        const auto window = item.hwndItem;
        POINT cursor {};
        GetCursorPos(&cursor);
        ScreenToClient(window, &cursor);
        DWORD_PTR data = 0;
        GetWindowSubclass(window, IconButtonInput, 1, &data);
        const auto surface = static_cast<Surface>(data);
        const auto& colors = Theme::Current();
        const bool enabled = IsWindowEnabled(window) != FALSE;
        const bool pressed = enabled && (item.itemState & ODS_SELECTED);
        const ControlStyle::Button button { reinterpret_cast<HICON>(SendMessageW(window, BM_GETIMAGE, IMAGE_ICON, 0)),
            iconSize, enabled, enabled && Contains(window, surface, item.rcItem, cursor),
            enabled && (highlighted || pressed), pressed,
            (item.itemState & ODS_FOCUS) && !(item.itemState & ODS_NOFOCUSRECT),
            surface == Surface::TabStrip ? colors.tabStrip : colors.background };
        PaintPanel(window, item.hDC, item.rcItem, [&](HDC dc) {
            ControlStyle::For(window).DrawButton(window, dc, item.rcItem, button);
        });
    }
}
