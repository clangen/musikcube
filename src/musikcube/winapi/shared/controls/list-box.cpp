#include "list-box.h"
#include "drawing/panel.h"
#include "theme/theme.h"
#include <commctrl.h>
#include <algorithm>

namespace wtl {
    namespace {
        enum DrawState : DWORD_PTR { Idle, Sizing, Painting };

        LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);

        // Owner-drawn list boxes can send WM_DRAWITEM directly during selection
        // and resize. Only intercept messages originating from decorated lists.
        LRESULT CALLBACK ParentInput(HWND parent, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(parent, ParentInput, id);
            }
            if (message != WM_DRAWITEM) {
                return DefSubclassProc(parent, message, w, l);
            }
            const auto& item = *reinterpret_cast<DRAWITEMSTRUCT*>(l);
            DWORD_PTR state = Idle;
            if (item.CtlType != ODT_LISTBOX || !GetWindowSubclass(item.hwndItem, Input, 1, &state)) {
                return DefSubclassProc(parent, message, w, l);
            }
            if (state == Sizing) {
                return TRUE;
            }
            if (state == Painting) {
                // WM_PRINTCLIENT hides and restores focus on the live window.
                // Painting those rows directly clears their acrylic alpha. Put
                // the keyboard cue in the buffered row instead.
                if (item.itemAction == ODA_FOCUS) {
                    return TRUE;
                }
                auto row = item;
                if (GetFocus() == row.hwndItem && SendMessageW(row.hwndItem, LB_GETCARETINDEX, 0, 0) == row.itemID &&
                    !(SendMessageW(row.hwndItem, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS))
                {
                    row.itemState |= ODS_FOCUS;
                }
                return DefSubclassProc(parent, message, w, reinterpret_cast<LPARAM>(&row));
            }
            if (GetObjectType(item.hDC) == OBJ_DC || HasBackdrop(item.hwndItem)) {
                // Selection can draw before the owner receives LBN_SELCHANGE.
                // Paint on screen once the row's actions and selection agree.
                InvalidateRect(item.hwndItem, &item.rcItem, FALSE);
                return TRUE;
            }
            LRESULT result = TRUE;
            PaintBuffered(item.hDC, item.rcItem, [&](HDC dc) {
                auto row = item;
                row.hDC = dc;
                result = DefSubclassProc(parent, message, w, reinterpret_cast<LPARAM>(&row));
            });
            return result;
        }

        LRESULT CALLBACK Input(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR state) {
            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(list, Input, id);
            }
            if (message == WM_SIZE) {
                SetWindowSubclass(list, Input, id, Sizing);
                const auto result = DefSubclassProc(list, message, w, l);
                SetWindowSubclass(list, Input, id, state);
                InvalidateRect(list, nullptr, FALSE);
                return result;
            }
            if (message == WM_ERASEBKGND) {
                if (state == Idle && !HasBackdrop(list)) {
                    // Erase only the unused area below the last item. The
                    // row backgrounds are already covered by the owner.
                    RECT area {}, last {};
                    GetClientRect(list, &area);
                    const auto count = SendMessageW(list, LB_GETCOUNT, 0, 0);
                    if (count > 0 &&
                        SendMessageW(list, LB_GETITEMRECT, count - 1, reinterpret_cast<LPARAM>(&last)) != LB_ERR)
                    {
                        area.top = std::clamp<LONG>(last.bottom, 0, area.bottom);
                    }
                    FillPanel(list, reinterpret_cast<HDC>(w), area, Theme::Current().background);
                }
                return 1;
            }
            if ((message == WM_PAINT || message == WM_PRINTCLIENT) && state != Painting) {
                return ListBox::Paint(list, message, w, [&](HDC dc) {
                    DefSubclassProc(list, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
                });
            }
            return DefSubclassProc(list, message, w, l);
        }
    }

    LRESULT ListBox::Paint(HWND list, UINT message, WPARAM w, const std::function<void(HDC)>& draw) {
        PAINTSTRUCT paint {};
        HDC output = message == WM_PAINT ? BeginPaint(list, &paint) : reinterpret_cast<HDC>(w);
        RECT bounds {};
        GetClientRect(list, &bounds);
        PaintPanel(list, output, bounds, [&](HDC dc) {
            FillPanel(list, dc, bounds, Theme::Current().background);
            DWORD_PTR state = Idle;
            GetWindowSubclass(list, Input, 1, &state);
            SetWindowSubclass(list, Input, 1, Painting);
            draw(dc);
            SetWindowSubclass(list, Input, 1, state);
        });
        if (message == WM_PAINT) {
            EndPaint(list, &paint);
        }
        return 0;
    }

    bool ListBox::Attach(HWND list) {
        wchar_t name[32] {};
        if (!GetClassNameW(list, name, 32) || lstrcmpiW(name, L"ListBox") ||
            !(GetWindowLongPtrW(list, GWL_STYLE) & (LBS_OWNERDRAWFIXED | LBS_OWNERDRAWVARIABLE)))
        {
            return false;
        }

        return SetWindowSubclass(GetParent(list), ParentInput, 1, 0) && SetWindowSubclass(list, Input, 1, Idle);
    }
}
