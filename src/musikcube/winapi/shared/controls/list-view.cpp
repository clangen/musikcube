#include "list-view.h"
#include "layout/measure.h"
#include <commctrl.h>
#include "drawing/buffered-paint.h"
#include "drawing/frame.h"
#include "theme/theme.h"
#include <algorithm>
#include <numeric>
#include <windowsx.h>

namespace wtl {
    namespace {
        constexpr int HeaderInset = 5;
        constexpr int SortSpace = 10;

        LRESULT CALLBACK HeaderPaint(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
            if (message == WM_MOUSEMOVE && wtl::Theme::IsDark() && GetCapture() != window) {
                TRACKMOUSEEVENT tracking { sizeof(tracking), TME_LEAVE, window, 0 };
                TrackMouseEvent(&tracking);
                HDHITTESTINFO hit {};
                hit.pt = { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
                const auto item = SendMessageW(window, HDM_HITTEST, 0, reinterpret_cast<LPARAM>(&hit));

                // A pointer moving within one cell does not change its appearance.
                const auto hot = static_cast<DWORD_PTR>(item + 1);

                if (hot != data) {
                    SetWindowSubclass(window, HeaderPaint, 1, hot);
                    InvalidateRect(window, nullptr, FALSE);
                }
            }

            if (message == WM_MOUSELEAVE && data != 0) {
                SetWindowSubclass(window, HeaderPaint, 1, 0);
                InvalidateRect(window, nullptr, FALSE);
            }

            if (message == WM_CAPTURECHANGED) {
                const auto result = DefSubclassProc(window, message, w, l);
                InvalidateRect(window, nullptr, FALSE);
                InvalidateRect(GetParent(window), nullptr, FALSE);

                return result;
            }

            if (message == WM_ERASEBKGND) {
                return 1;
            }

            if (message == WM_PAINT || message == WM_PRINTCLIENT) {
                PAINTSTRUCT paint {};
                HDC output = message == WM_PAINT ? BeginPaint(window, &paint) : reinterpret_cast<HDC>(w);
                RECT bounds {};
                GetClientRect(window, &bounds);
                wtl::PaintBuffered(output, bounds, [&](HDC dc) {
                    if (!Theme::IsDark()) {
                        // Keep the native light header, but paint it into the same buffer.
                        DefSubclassProc(window, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
                        return;
                    }
                    const auto& palette = wtl::Theme::Current();
                    HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
                    SetDCBrushColor(dc, palette.listHeader);
                    FillRect(dc, &bounds, brush);
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, palette.foreground);
                    SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0)));
                    POINT cursor {};
                    GetCursorPos(&cursor);
                    ScreenToClient(window, &cursor);

                    for (int i = 0; i < Header_GetItemCount(window); ++i) {
                        RECT item {};

                        if (!Header_GetItemRect(window, i, &item)) {
                            continue;
                        }

                        if (PtInRect(&item, cursor) && GetCapture() != window) {
                            SetDCBrushColor(dc, palette.listHeaderHover);
                            FillRect(dc, &item, brush);
                        }

                        RECT separator { item.right - 1, item.top + 4, item.right, item.bottom - 4 };
                        SetDCBrushColor(dc, palette.listHeaderSeparator);
                        FillRect(dc, &separator, brush);
                        wchar_t label[256] {};
                        HDITEMW data {};
                        data.mask = HDI_TEXT | HDI_FORMAT;
                        data.pszText = label;
                        data.cchTextMax = static_cast<int>(std::size(label));
                        Header_GetItem(window, i, &data);
                        RECT text = item;
                        text.left += HeaderInset;
                        text.right -= HeaderInset;

                        if (data.fmt & (HDF_SORTUP | HDF_SORTDOWN)) {
                            const int middle = (item.top + item.bottom) / 2;
                            const int x = item.right - 9;
                            POINT arrow[3] { { x - 3, middle + 2 }, { x + 3, middle + 2 }, { x, middle - 2 } };

                            if (data.fmt & HDF_SORTDOWN) {
                                arrow[0].y = arrow[1].y = middle - 2;
                                arrow[2].y = middle + 2;
                            }

                            SelectObject(dc, GetStockObject(NULL_PEN));
                            SetDCBrushColor(dc, palette.foreground);
                            SelectObject(dc, brush);
                            Polygon(dc, arrow, 3);
                            text.right -= SortSpace;
                        }

                        const auto align = data.fmt & HDF_RIGHT ? DT_RIGHT
                            : data.fmt & HDF_CENTER             ? DT_CENTER
                                                                : DT_LEFT;
                        DrawTextW(
                            dc, label, -1, &text, align | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
                    }
                });

                if (message == WM_PAINT) {
                    EndPaint(window, &paint);
                }

                return 0;
            }

            return DefSubclassProc(window, message, w, l);
        }
    }

    ListView::~ListView() {
        Detach();
    }

    bool ListView::Attach(HWND list) {
        if (window) {
            return window == list;
        }
        wchar_t name[64] {};
        DWORD_PTR existing = 0;
        if (!GetClassNameW(list, name, static_cast<int>(std::size(name))) || _wcsicmp(name, WC_LISTVIEWW) ||
            (GetWindowLongPtrW(list, GWL_STYLE) & LVS_TYPEMASK) != LVS_REPORT ||
            GetWindowSubclass(list, Input, 1, &existing) ||
            !SetWindowSubclass(list, Input, 1, reinterpret_cast<DWORD_PTR>(this)))
        {
            return false;
        }
        window = list;
        if (!(GetWindowLongPtrW(list, GWL_STYLE) & LVS_NOCOLUMNHEADER)) {
            SetWindowSubclass(ListView_GetHeader(list), HeaderPaint, 1, 0);
        }
        ListView_SetExtendedListViewStyleEx(list, LVS_EX_DOUBLEBUFFER, LVS_EX_DOUBLEBUFFER);
        ApplyTheme(list);
        Frame::Opaque(list);
        return true;
    }

    void ListView::Detach() {
        if (window) {
            if (HWND header = ListView_GetHeader(window)) {
                RemoveWindowSubclass(header, HeaderPaint, 1);
            }
            RemoveWindowSubclass(window, Input, 1);
            window = nullptr;
            fill = -1;
            fittedWidth = 0;
            fittedCount = 0;
            proportions.clear();
            appliedWidths.clear();
            this->minimumWidths.clear();
        }
    }

    void ListView::ApplyTheme(HWND list) {
        const auto& palette = Theme::Current();
        ListView_SetBkColor(list, palette.surface);
        ListView_SetTextBkColor(list, palette.surface);
        ListView_SetTextColor(list, palette.foreground);
    }

    void ListView::FillColumn(int column) {
        fill = column;
        fittedWidth = 0;
        ResizeColumn();
    }

    void ListView::ResizeColumn(int width) {
        if (!window || fill < 0 || sizing) {
            return;
        }

        const int count = Header_GetItemCount(ListView_GetHeader(window));
        if (fill >= count) {
            return;
        }

        if (width < 0) {
            RECT bounds {};
            GetWindowRect(window, &bounds);
            width = bounds.right - bounds.left;
        }
        // Reserve the scrollbar before the first page arrives and leave room
        // for the border even while Windows is recalculating the client area.
        const UINT dpi = GetDpiForWindow(window);
        const int padding = GetWindowLongPtrW(window, GWL_STYLE) & WS_BORDER ? MulDiv(4, dpi, 96) : 0;
        width -= GetSystemMetricsForDpi(SM_CXVSCROLL, dpi) + padding;
        for (int i = 0; i < count; ++i) {
            if (i != fill) {
                width -= ListView_GetColumnWidth(window, i);
            }
        }
        width = std::max(0, width);

        // Native scrollbar changes can send a nested WM_SIZE.
        if (width != ListView_GetColumnWidth(window, fill)) {
            sizing = true;
            ListView_SetColumnWidth(window, fill, width);
            sizing = false;
        }
    }

    int ListView::HeaderWidth(HWND header, const wchar_t* text) {
        return TextMetrics(header).Width(text) + 2 * HeaderInset + SortSpace;
    }

    void ListView::SetColumnMinimums(std::vector<int> widths) {
        if (this->minimumWidths != widths) {
            this->minimumWidths = std::move(widths);
            this->fittedCount = 0;
        }
    }

    void ListView::FitColumns(int available) {
        if (!window || available <= 0) {
            return;
        }
        fill = -1;
        const int count = Header_GetItemCount(ListView_GetHeader(window));
        if (count <= 0 || (fittedWidth == available && fittedCount == count)) {
            return;
        }

        // Retain proportions for trailing columns that are temporarily hidden.
        auto current = appliedWidths;
        if (size_t(count) > current.size()) {
            current.resize(count);
        }
        for (int i = 0; i < count; ++i) {
            current[i] = ListView_GetColumnWidth(window, i);
        }
        // Never rebase on our own rounded widths. Otherwise resizing back and
        // forth slowly changes the user's proportions.
        if (current != appliedWidths) {
            proportions = current;
        }
        const int total = std::accumulate(proportions.begin(), proportions.begin() + count, 0);
        if (total <= 0) {
            return;
        }

        /* a fully transparent layer is covered by the frame preview. batch
        its column changes before the layer paints again on release. */
        BYTE alpha = 0;
        DWORD flags = 0;
        const bool pauseRedraw = IsWindowVisible(this->window) &&
            (!Frame::IsOpaqueLayer(this->window) ||
                (GetLayeredWindowAttributes(this->window, nullptr, &alpha, &flags) && flags == LWA_ALPHA && !alpha));
        if (pauseRedraw) {
            SendMessageW(window, WM_SETREDRAW, FALSE, 0);
        }
        appliedWidths.resize(current.size());
        for (int i = 0; i < count; ++i) {
            appliedWidths[i] = MulDiv(proportions[i], available, total);
        }

        /* take space for short columns from the surplus of the others.
        preserve the user's proportions for when the window grows again. */
        if (this->minimumWidths.size() >= size_t(count)) {
            int room = available;
            int surplus = 0;
            for (int i = 0; i < count; ++i) {
                room -= this->minimumWidths[i];
                surplus += std::max(0, appliedWidths[i] - this->minimumWidths[i]);
            }
            for (int i = 0; i < count; ++i) {
                const int extra = std::max(0, appliedWidths[i] - this->minimumWidths[i]);
                const int share = surplus && room > 0 ? MulDiv(extra, room, surplus) : 0;
                appliedWidths[i] = this->minimumWidths[i] + share;
                room -= share;
                surplus -= extra;
            }
        }

        for (int i = 0; i < count; ++i) {
            if (this->appliedWidths[i] != current[i]) {
                ListView_SetColumnWidth(this->window, i, this->appliedWidths[i]);
            }
        }
        if (pauseRedraw) {
            SendMessageW(window, WM_SETREDRAW, TRUE, 0);
        }
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        fittedWidth = available;
        fittedCount = count;
    }

    void ListView::RedrawVisible(size_t first, size_t count) const {
        if (!window || !count) {
            return;
        }
        const auto top = size_t(std::max(0, ListView_GetTopIndex(window)));
        const auto begin = std::max(top, first);
        // Include a partially visible bottom row and avoid overflowing first + count.
        const auto end =
            std::min(size_t(ListView_GetItemCount(window)), top + std::max(0, ListView_GetCountPerPage(window)) + 1);
        if (begin < end && begin - first < count) {
            const auto last = first + std::min(count, end - first) - 1;
            ListView_RedrawItems(window, static_cast<int>(begin), static_cast<int>(last));
        }
    }

    void ListView::SetSortIndicator(int column, bool descending) {
        if (!window) {
            return;
        }
        auto header = ListView_GetHeader(window);

        for (int i = 0; i < Header_GetItemCount(header); ++i) {
            HDITEM item {};
            item.mask = HDI_FORMAT;

            if (!Header_GetItem(header, i, &item)) {
                continue;
            }

            item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);

            if (i == column) {
                item.fmt |= descending ? HDF_SORTDOWN : HDF_SORTUP;
            }

            Header_SetItem(header, i, &item);
        }
    }

    RECT ListView::Gutter() const {
        RECT client {};
        GetClientRect(window, &client);
        auto header = ListView_GetHeader(window);

        if (header && IsWindowVisible(header)) {
            RECT bounds {};
            GetWindowRect(header, &bounds);
            ::MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&bounds), 2);
            client.top = std::clamp(static_cast<int>(bounds.bottom), 0, static_cast<int>(client.bottom));
        }

        int edge = 0;

        for (int i = 0; i < Header_GetItemCount(header); ++i) {
            RECT column {};

            if (Header_GetItemRect(header, i, &column)) {
                ::MapWindowPoints(header, window, reinterpret_cast<POINT*>(&column), 2);
                edge = std::max(edge, static_cast<int>(column.right));
            }
        }

        client.left = std::clamp(edge, 0, static_cast<int>(client.right));

        return client;
    }

    LRESULT CALLBACK ListView::Input(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& self = *reinterpret_cast<ListView*>(data);
        if (message == WM_NCDESTROY) {
            self.Detach();
        }
        else if (message == WM_WINDOWPOSCHANGING && self.fill >= 0) {
            // A shrinking list decides whether to show a horizontal scrollbar
            // before WM_SIZE. Narrow its column before the native size changes.
            const auto& next = *reinterpret_cast<const WINDOWPOS*>(l);
            RECT bounds {};
            if (!(next.flags & SWP_NOSIZE) && GetWindowRect(window, &bounds) && next.cx < bounds.right - bounds.left) {
                self.ResizeColumn(next.cx);
            }
        }
        else if (message == WM_SIZE || message == WM_DPICHANGED_AFTERPARENT) {
            const auto result = DefSubclassProc(window, message, w, l);
            self.ResizeColumn();
            return result;
        }
        else if (message == WM_PAINT && GetCapture() != ListView_GetHeader(window)) {
            RECT dirty {};
            // The checklist paints through the space reserved for a scrollbar.
            // Native selection changes only invalidate up to the column edge.
            const bool checklist = self.fill == 0 && (ListView_GetExtendedListViewStyle(window) & LVS_EX_CHECKBOXES);
            if ((self.fill < 0 || checklist) && GetUpdateRect(window, &dirty, FALSE)) {
                // Extend only the damaged rows into the unoccupied strip. Invalidating
                // the full height turns a one-row scroll into a full list repaint.
                RECT gutter = self.Gutter();
                gutter.top = std::max(gutter.top, dirty.top);
                gutter.bottom = std::min(gutter.bottom, dirty.bottom);
                if (!IsRectEmpty(&gutter)) {
                    InvalidateRect(window, &gutter, FALSE);
                }
            }
        }

        return DefSubclassProc(window, message, w, l);
    }

    LRESULT ListView::BeginRowPaint(const RECT& bounds) {
        // During hover, the native list can send CDDS_PREPAINT with an empty
        // rectangle. Requesting item callbacks then would draw directly
        // onto the visible row, bypassing the list's double buffer.
        if (IsRectEmpty(&bounds)) {
            return CDRF_DODEFAULT;
        }
        return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
    }

    LRESULT ListView::DrawCheckList(const NMCUSTOMDRAW& item) {
        HWND list = item.hdr.hwndFrom;
        if (item.dwDrawStage == CDDS_PREPAINT) {
            return BeginRowPaint(item.rc);
        }
        if (item.dwDrawStage == CDDS_POSTPAINT) {
            PaintEmptyArea(list, item.hdc);
        }
        if (item.dwDrawStage != CDDS_ITEMPREPAINT) {
            return CDRF_DODEFAULT;
        }

        const int row = static_cast<int>(item.dwItemSpec);
        RECT label {}, line {};
        auto images = ListView_GetImageList(list, LVSIL_STATE);
        int width = 0, height = 0;
        if (!images || !ImageList_GetIconSize(images, &width, &height) ||
            !ListView_GetItemRect(list, row, &label, LVIR_LABEL))
        {
            return CDRF_DODEFAULT;
        }

        // Keep the native checkbox and its hit target. Draw the selection
        // ourselves so Windows doesn't replace it when focus moves to an edit.
        GetClientRect(list, &line);
        line.top = label.top;
        line.bottom = label.bottom;
        const bool selected = ListView_GetItemState(list, row, LVIS_SELECTED) != 0;
        const bool hot = (item.uItemState & CDIS_HOT) || ListView_GetHotItem(list) == row;
        const auto& palette = Theme::Current();
        HDC dc = item.hdc;
        const int saved = SaveDC(dc);
        SetDCBrushColor(dc, selected ? palette.selection : hot ? palette.hover : palette.surface);
        FillRect(dc, &line, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        ImageList_Draw(images, ListView_GetCheckState(list, row), dc, (label.left - width) / 2,
            (label.top + label.bottom - height) / 2, ILD_TRANSPARENT);

        wchar_t text[512] {};
        ListView_GetItemText(list, row, 0, text, static_cast<int>(std::size(text)));
        const int padding = MulDiv(3, GetDpiForWindow(list), USER_DEFAULT_SCREEN_DPI);
        label.left += padding;
        label.right = line.right - padding;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, selected ? palette.selectionText : palette.foreground);
        DrawTextW(dc, text, -1, &label, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        FinishRow(list, dc, line, row, selected, {});
        RestoreDC(dc, saved);
        return CDRF_SKIPDEFAULT;
    }

    void ListView::PaintEmptyArea(HWND window, HDC dc, int contentTop) {
        RECT client {};
        GetClientRect(window, &client);
        const int count = ListView_GetItemCount(window);
        const int firstVisible = std::max(0, ListView_GetTopIndex(window));
        const int lastVisible = std::min(count, firstVisible + ListView_GetCountPerPage(window) + 1);
        RECT empty = client;

        if (count == 0) {
            empty.top = contentTop;
        }
        else if (lastVisible == count) {
            RECT last {};

            if (ListView_GetItemRect(window, count - 1, &last, LVIR_BOUNDS)) {
                empty.top = std::clamp(
                    static_cast<int>(last.bottom), static_cast<int>(contentTop), static_cast<int>(client.bottom));
            }
            else {
                empty.top = client.bottom;
            }
        }
        else {
            empty.top = client.bottom;
        }

        if (!IsRectEmpty(&empty)) {
            // Column dividers belong to the header, not the empty content area.
            SetDCBrushColor(dc, wtl::Theme::Current().surface);
            FillRect(dc, &empty, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
    }

    void ListView::PaintGutter(HDC dc, const RowColor& rowColor, DropMarker marker) const {
        if (!window || !rowColor) {
            return;
        }
        RECT gutter = Gutter();
        PaintEmptyArea(window, dc, gutter.top);

        if (IsRectEmpty(&gutter)) {
            return;
        }

        const int saved = SaveDC(dc);
        if (!saved) {
            return;
        }
        IntersectClipRect(dc, gutter.left, gutter.top, gutter.right, gutter.bottom);
        const int first = std::max(0, ListView_GetTopIndex(window));
        const int end = std::min(ListView_GetItemCount(window), first + ListView_GetCountPerPage(window) + 1);

        for (int row = first; row < end; ++row) {
            RECT line {};

            if (!ListView_GetItemRect(window, row, &line, LVIR_BOUNDS)) {
                continue;
            }

            const RECT strip { gutter.left, line.top, gutter.right, line.bottom };
            if (!RectVisible(dc, &strip)) {
                continue;
            }
            line.left = 0;
            line.right = gutter.right;
            const bool selected = (ListView_GetItemState(window, row, LVIS_SELECTED) & LVIS_SELECTED) != 0;
            SetDCBrushColor(dc, rowColor(row, selected));
            FillRect(dc, &line, (HBRUSH) GetStockObject(DC_BRUSH));

            FinishRow(window, dc, line, row, selected, marker);
        }

        RestoreDC(dc, saved);
    }

    void ListView::FinishRow(HWND list, HDC dc, RECT line, int row, bool selected, DropMarker marker) {
        if (selected && ::GetFocus() == list && ListView_GetItemState(list, row, LVIS_FOCUSED) &&
            !(::SendMessageW(list, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS))
        {
            DrawFocusRect(dc, &line);
        }
        if (row == marker.row) {
            if (marker.after) {
                line.top = line.bottom - marker.thickness;
            }
            else {
                line.bottom = line.top + marker.thickness;
            }
            SetDCBrushColor(dc, Theme::Current().dropBorder);
            FillRect(dc, &line, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }
    }
}
