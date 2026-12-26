#include "list-view-model.h"
#include "list-view.h"
#include <algorithm>

namespace wtl {
    bool ListViewModel::Refresh(HWND list, RefreshMode mode) const {
        const auto style = GetWindowLongPtrW(list, GWL_STYLE);
        const int count = Count();
        if ((style & (LVS_TYPEMASK | LVS_OWNERDATA)) != (LVS_REPORT | LVS_OWNERDATA) || count < 0) {
            return false;
        }
        return SendMessageW(list, LVM_SETITEMCOUNT, count, static_cast<LPARAM>(mode)) != FALSE;
    }

    LRESULT ListViewModel::Notify(NMHDR& notification, BOOL& handled) {
        handled = TRUE;
        switch (notification.code) {
            case LVN_GETDISPINFOW: {
                auto& item = reinterpret_cast<NMLVDISPINFOW&>(notification).item;
                if ((item.mask & LVIF_TEXT) && item.pszText && item.cchTextMax > 0) {
                    item.pszText[0] = L'\0';
                    if (item.iItem >= 0 && item.iItem < Count() && item.iSubItem >= 0) {
                        const auto text = Text(item.iItem, item.iSubItem);
                        const size_t length = std::min(text.size(), static_cast<size_t>(item.cchTextMax - 1));
                        text.copy(item.pszText, length);
                        item.pszText[length] = L'\0';
                    }
                }
                return 0;
            }
            case LVN_ODCACHEHINT: {
                const auto& hint = reinterpret_cast<NMLVCACHEHINT&>(notification);
                const int first = std::max(0, hint.iFrom);
                const int last = std::min(Count() - 1, hint.iTo);
                if (first <= last) {
                    Prefetch(first, last);
                }
                return 0;
            }
            case NM_CUSTOMDRAW:
                return Paint(reinterpret_cast<NMLVCUSTOMDRAW&>(notification));
            default:
                handled = FALSE;
                return 0;
        }
    }

    RECT ListViewModel::Row::Cell(int column) const {
        /* LVIR_BOUNDS for column zero spans the whole row. the header
        gives the exact edges for every column. */
        RECT cell {};
        if (!this->header || !Header_GetItemRect(this->header, column, &cell)) {
            return {};
        }
        MapWindowPoints(this->header, this->window, reinterpret_cast<POINT*>(&cell), 2);
        cell.top = this->bounds.top;
        cell.bottom = this->bounds.bottom;
        return cell;
    }

    LRESULT ListViewModel::Paint(const NMLVCUSTOMDRAW& draw) const {
        const auto& item = draw.nmcd;
        const HWND list = item.hdr.hwndFrom;
        if (item.dwDrawStage == CDDS_PREPAINT) {
            return ListView::BeginRowPaint(item.rc);
        }
        if (item.dwDrawStage == CDDS_POSTPAINT) {
            const int saved = SaveDC(item.hdc);
            if (saved) {
                DrawGutter(list, item.hdc);
                RestoreDC(item.hdc, saved);
            }
            return CDRF_DODEFAULT;
        }

        const bool after = item.dwDrawStage == CDDS_ITEMPOSTPAINT;
        if (!after && item.dwDrawStage != CDDS_ITEMPREPAINT) {
            return CDRF_DODEFAULT;
        }
        const int count = Count();
        if (count <= 0 || item.dwItemSpec >= static_cast<DWORD_PTR>(count)) {
            return CDRF_DODEFAULT;
        }

        /* a partial repaint can cover just one cell. keep the full row
        geometry so text and selection stay put within the dirty region. */
        const int index = static_cast<int>(item.dwItemSpec);
        RECT bounds {}, client {};
        if (!ListView_GetItemRect(list, index, &bounds, LVIR_BOUNDS) || !GetClientRect(list, &client)) {
            return CDRF_DODEFAULT;
        }
        bounds.left = client.left;
        bounds.right = client.right;

        /* CDIS_SELECTED can also be set for unselected cells in themed lists. */
        const bool selected = ListView_GetItemState(list, index, LVIS_SELECTED) != 0;
        const Row row { list, ListView_GetHeader(list), item.hdc, bounds, index, selected };
        if (!after) {
            const int saved = SaveDC(item.hdc);
            if (saved) {
                const bool painted = DrawRow(row);
                RestoreDC(item.hdc, saved);
                if (painted) {
                    return CDRF_SKIPDEFAULT;
                }
            }
            return this->columns.empty() ? CDRF_DODEFAULT : CDRF_NOTIFYPOSTPAINT;
        }

        for (int column : this->columns) {
            const RECT cell = row.Cell(column);
            if (IsRectEmpty(&cell) || !RectVisible(item.hdc, &cell)) {
                continue;
            }
            const int saved = SaveDC(item.hdc);
            if (saved) {
                IntersectClipRect(item.hdc, cell.left, cell.top, cell.right, cell.bottom);
                DrawCell(row, column, cell);
                RestoreDC(item.hdc, saved);
            }
        }
        return CDRF_DODEFAULT;
    }
}
