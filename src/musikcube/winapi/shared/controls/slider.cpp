#include "slider.h"
#include "theme/theme.h"
#include "drawing/panel.h"
#include "drawing/control-style.h"
#include <windowsx.h>
#include <algorithm>

namespace wtl {
    namespace {
        constexpr wchar_t KeyboardSeek[] = L"wtl.Slider.KeyboardSeek";

        struct Track {
            RECT bounds;
            bool vertical;
            const ControlStyle& style;
        };

        Track Channel(HWND bar) {
            RECT r {};
            GetClientRect(bar, &r);
            const auto dpi = GetDpiForWindow(bar);
            const bool vertical = (GetWindowLongPtrW(bar, GWL_STYLE) & TBS_VERT) != 0;
            const auto& style = vertical ? ControlStyle::Solid() : ControlStyle::For(bar);
            const int thickness = MulDiv(style.trackHeight, dpi, USER_DEFAULT_SCREEN_DPI);
            // Both input and painting use the same endpoints, even in narrow panes.
            const int length = vertical ? r.bottom : r.right;
            const int inset = std::min(MulDiv(style.trackInset, dpi, USER_DEFAULT_SCREEN_DPI), length / 4);
            if (vertical) {
                r.left = (r.right - thickness) / 2;
                r.right = r.left + thickness;
                InflateRect(&r, 0, -inset);
            }
            else {
                r.top = (r.bottom - thickness) / 2;
                r.bottom = r.top + thickness;
                InflateRect(&r, -inset, 0);
            }

            return { r, vertical, style };
        }

        LRESULT CALLBACK BarInput(HWND bar, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
            /* native trackbars send line and page notifications on key
            down and TB_ENDTRACK on release. keep clock updates from
            resetting a keyboard seek while the key is held. */
            if (message == WM_KEYDOWN && w >= VK_PRIOR && w <= VK_DOWN) {
                SetPropW(bar, KeyboardSeek, bar);
            }
            else if (message == WM_KEYUP || message == WM_KILLFOCUS || message == WM_NCDESTROY) {
                RemovePropW(bar, KeyboardSeek);
            }

            if (message == WM_ERASEBKGND) {
                return 1;
            }

            if (message == TBM_SETPOS && w) {
                const auto before = SendMessageW(bar, TBM_GETPOS, 0, 0);
                const auto result = DefSubclassProc(bar, message, FALSE, l);

                // The native control invalidates only the thumb. Our fill spans the channel.
                if (SendMessageW(bar, TBM_GETPOS, 0, 0) != before) {
                    InvalidateRect(bar, nullptr, FALSE);
                }

                return result;
            }

            if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
                SetFocus(bar);
                SetCapture(bar);
            }
            else if ((message != WM_LBUTTONUP && message != WM_MOUSEMOVE) || GetCapture() != bar) {
                return DefSubclassProc(bar, message, w, l);
            }

            const auto track = Channel(bar);
            const auto& rect = track.bounds;
            const int length = track.vertical ? rect.bottom - rect.top : rect.right - rect.left;
            const int offset = track.vertical ? GET_Y_LPARAM(l) - rect.top : GET_X_LPARAM(l) - rect.left;
            const int minimum = int(SendMessageW(bar, TBM_GETRANGEMIN, 0, 0));
            const int maximum = int(SendMessageW(bar, TBM_GETRANGEMAX, 0, 0));
            const int span = std::max(1, length - 1);
            const int position = minimum + MulDiv(std::clamp(offset, 0, span), maximum - minimum, span);
            SendMessageW(bar, TBM_SETPOS, TRUE, position);
            bool finished = message == WM_LBUTTONUP;

            if (finished) {
                ReleaseCapture();
            }

            SendMessageW(GetParent(bar), track.vertical ? WM_VSCROLL : WM_HSCROLL,
                MAKEWPARAM(finished ? TB_ENDTRACK : TB_THUMBTRACK, position), (LPARAM) bar);
            return 0;
        }
    }

    bool Slider::Tracking(HWND bar) {
        return GetCapture() == bar || GetPropW(bar, KeyboardSeek) != nullptr;
    }

    RECT Slider::TrackBounds(HWND bar) {
        return Channel(bar).bounds;
    }

    bool Slider::Attach(HWND bar) {
        wchar_t name[32] {};
        return GetClassNameW(bar, name, 32) && !lstrcmpiW(name, TRACKBAR_CLASSW) &&
            SetWindowSubclass(bar, BarInput, 1, 0);
    }

    static void PaintSlider(const NMCUSTOMDRAW& draw, bool centered) {
        HWND bar = draw.hdr.hwndFrom;
        RECT client {};
        GetClientRect(bar, &client);
        FillPanel(bar, draw.hdc, client, Theme::Current().background);
        auto [channel, vertical, style] = Channel(bar);
        InflateRect(&channel, -style.trackBorder, -style.trackBorder);
        const int minimum = int(SendMessageW(bar, TBM_GETRANGEMIN, 0, 0));
        const int value = int(SendMessageW(bar, TBM_GETPOS, 0, 0)) - minimum;
        const int range = int(SendMessageW(bar, TBM_GETRANGEMAX, 0, 0)) - minimum;
        const int length = vertical ? channel.bottom - channel.top : channel.right - channel.left;

        if (length <= 0 || range <= 0 || IsRectEmpty(&channel)) {
            return;
        }

        const int offset = MulDiv(length - 1, value, range);
        const int marker = (vertical ? channel.top : channel.left) + offset;
        const bool focused = GetFocus() == bar && !(SendMessageW(bar, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
        RECT fill = channel;

        if (centered && vertical) {
            const int middle = channel.top + (length - 1) / 2;
            fill.top = std::min(middle, marker);
            fill.bottom = std::max(middle, marker) + 1;
        }
        else if (vertical) {
            fill.top = channel.top + MulDiv(length, value, range);
        }
        else {
            fill.right = channel.left + MulDiv(length, value, range);
        }

        style.DrawSlider(bar, draw.hdc, { channel, fill, marker, vertical, focused });
    }

    LRESULT Slider::Draw(const NMCUSTOMDRAW& draw, bool centered) {
        if (draw.dwDrawStage != CDDS_PREPAINT) {
            return CDRF_DODEFAULT;
        }

        RECT client {};
        GetClientRect(draw.hdr.hwndFrom, &client);
        int width = client.right - client.left, height = client.bottom - client.top;

        if (width <= 0 || height <= 0) {
            return CDRF_SKIPDEFAULT;
        }

        PaintPanel(draw.hdr.hwndFrom, draw.hdc, client, [&](HDC dc) {
            auto buffered = draw;
            buffered.hdc = dc;
            PaintSlider(buffered, centered);
        });

        return CDRF_SKIPDEFAULT;
    }
}
