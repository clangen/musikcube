#include "label.h"
#include "drawing/panel.h"
#include "theme/theme.h"
#include <commctrl.h>
#include <memory>
#include <string>

namespace wtl {
    namespace {
        void PaintText(HWND label, HDC dc, RECT bounds, LONG_PTR style) {
            const auto& colors = Theme::Current();
            FillPanel(label, dc, bounds, colors.background);
            SetTextColor(dc, IsWindowEnabled(label) ? colors.foreground : colors.mutedForeground);
            SetBkMode(dc, TRANSPARENT);
            if (auto font = reinterpret_cast<HFONT>(SendMessageW(label, WM_GETFONT, 0, 0))) {
                SelectObject(dc, font);
            }

            const auto type = style & SS_TYPEMASK;
            UINT format = type == SS_RIGHT ? DT_RIGHT : type == SS_CENTER ? DT_CENTER : DT_LEFT;
            if (style & SS_NOPREFIX) {
                format |= DT_NOPREFIX;
            }
            if (style & SS_CENTERIMAGE) {
                format |= DT_SINGLELINE | DT_VCENTER;
            }
            else if (type != SS_SIMPLE && type != SS_LEFTNOWORDWRAP) {
                format |= DT_WORDBREAK;
            }
            switch (style & SS_ELLIPSISMASK) {
                case SS_ENDELLIPSIS:
                    format |= DT_END_ELLIPSIS;
                    break;
                case SS_PATHELLIPSIS:
                    format |= DT_PATH_ELLIPSIS;
                    break;
                case SS_WORDELLIPSIS:
                    format |= DT_WORD_ELLIPSIS;
                    break;
            }

            const int length = GetWindowTextLengthW(label);
            std::wstring text(length + 1, L'\0');
            GetWindowTextW(label, text.data(), length + 1);
            DrawPanelText(label, dc, text.c_str(), -1, bounds, format);
        }

        LRESULT CALLBACK Input(HWND label, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
            auto* painter = reinterpret_cast<Label::Painter*>(data);
            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(label, Input, id);
                delete painter;
            }
            if (message == WM_ERASEBKGND) {
                return 1;
            }
            if (message == WM_SETTEXT) {
                // A static can draw immediately on SetWindowText, bypassing the
                // buffer. Store the text and let the next paint display it.
                const auto result = DefWindowProcW(label, message, w, l);
                InvalidateRect(label, nullptr, FALSE);
                return result;
            }
            if (message == WM_SETFONT || message == WM_SIZE || message == WM_SHOWWINDOW ||
                message == WM_WINDOWPOSCHANGED)
            {
                const auto result = DefSubclassProc(label, message, w, message == WM_SETFONT ? FALSE : l);
                InvalidateRect(label, nullptr, FALSE);
                return result;
            }

            if (message == WM_PAINT || message == WM_PRINTCLIENT) {
                const auto style = GetWindowLongPtrW(label, GWL_STYLE);
                if (!painter && (style & SS_TYPEMASK) == SS_OWNERDRAW) {
                    return DefSubclassProc(label, message, w, l);
                }

                PAINTSTRUCT paint {};
                HDC output = message == WM_PAINT ? BeginPaint(label, &paint) : reinterpret_cast<HDC>(w);
                RECT bounds {};
                GetClientRect(label, &bounds);
                if (painter) {
                    PaintOpaque(label, output, bounds, [&](HDC dc) {
                        (*painter)(label, dc, bounds);
                    });
                }
                else {
                    PaintPanel(label, output, bounds, [&](HDC dc) {
                        PaintText(label, dc, bounds, style);
                    });
                }
                if (message == WM_PAINT) {
                    EndPaint(label, &paint);
                }
                return 0;
            }
            return DefSubclassProc(label, message, w, l);
        }
    }

    bool Label::Attach(HWND label) {
        return Attach(label, {});
    }

    bool Label::Attach(HWND label, Painter paint) {
        wchar_t name[32] {};
        DWORD_PTR data = 0;
        if (!GetClassNameW(label, name, 32) || lstrcmpiW(name, L"Static") || GetWindowSubclass(label, Input, 1, &data))
        {
            return false;
        }
        const auto type = GetWindowLongPtrW(label, GWL_STYLE) & SS_TYPEMASK;
        if (type != SS_LEFT && type != SS_RIGHT && type != SS_CENTER && type != SS_SIMPLE &&
            type != SS_LEFTNOWORDWRAP && type != SS_OWNERDRAW)
        {
            return false;
        }

        auto painter = paint ? std::make_unique<Painter>(std::move(paint)) : nullptr;
        if (!SetWindowSubclass(label, Input, 1, reinterpret_cast<DWORD_PTR>(painter.get()))) {
            return false;
        }
        painter.release();
        InvalidateRect(label, nullptr, FALSE);
        return true;
    }
}
