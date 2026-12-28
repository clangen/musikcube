#include "controls/list-view.h"
#include <commctrl.h>
#include "theme/theme.h"
#undef NDEBUG
#include <cassert>

namespace {
    struct Damage {
        int first = -1;
        int last = -1;
        RECT paint {};
    };

    LRESULT CALLBACK WatchRedraw(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        if (message == LVM_REDRAWITEMS) {
            auto& damage = *reinterpret_cast<Damage*>(data);
            damage = { static_cast<int>(w), static_cast<int>(l) };
        }
        else if (message == WM_PAINT) {
            GetUpdateRect(list, &reinterpret_cast<Damage*>(data)->paint, FALSE);
        }
        return DefSubclassProc(list, message, w, l);
    }

    void Insert(HWND list, int index, int width, int align = LVCFMT_LEFT) {
        LVCOLUMNW column {};
        column.mask = LVCF_WIDTH | LVCF_FMT;
        column.cx = width;
        column.fmt = align;
        assert(ListView_InsertColumn(list, index, &column) == index);
    }

    void CheckFill(HWND host, wtl::ListView& view) {
        HWND list = CreateWindowW(WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_OWNERDATA | LVS_NOCOLUMNHEADER, 0, 0, 360, 130, host,
            nullptr, GetModuleHandleW(nullptr), nullptr);
        assert(list);
        ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT);
        Insert(list, 0, 0);
        assert(view.Attach(list));
        assert(ListView_GetExtendedListViewStyle(list) & LVS_EX_FULLROWSELECT);
        assert(ListView_GetExtendedListViewStyle(list) & LVS_EX_DOUBLEBUFFER);
        assert(ListView_GetBkColor(list) == wtl::Theme::Current().surface);

        // A second decorator must not silently steal a live subclass.
        wtl::ListView other;
        assert(!other.Attach(list));
        view.FillColumn(0);
        const int emptyWidth = ListView_GetColumnWidth(list, 0);
        assert(emptyWidth > 0);
        ListView_SetItemCountEx(list, 1000, 0);
        UpdateWindow(list);
        assert(ListView_GetColumnWidth(list, 0) == emptyWidth);
        for (int width : { 260, 230, 450, 90 }) {
            MoveWindow(list, 0, 0, width, 130, TRUE);
            RECT client {};
            GetClientRect(list, &client);
            // The width must be correct synchronously, before WM_PRINT.
            assert(ListView_GetColumnWidth(list, 0) > 0 && ListView_GetColumnWidth(list, 0) <= client.right);
            assert(!(GetWindowLongPtrW(list, GWL_STYLE) & WS_HSCROLL));
        }

        // Read-ahead that completed after a scroll can only dirty visible items.
        Damage damage;
        ListView_EnsureVisible(list, 100, FALSE);
        const int first = ListView_GetTopIndex(list);
        assert(first > 0);
        assert(SetWindowSubclass(list, WatchRedraw, 1, reinterpret_cast<DWORD_PTR>(&damage)));
        view.RedrawVisible(0, first);
        assert(damage.first == -1);
        view.RedrawVisible(first - 1, 3);
        assert(damage.first == first && damage.last == first + 1);
        view.RedrawVisible(0, SIZE_MAX);
        assert(damage.first == first && damage.last == first + ListView_GetCountPerPage(list));
        RemoveWindowSubclass(list, WatchRedraw, 1);
        DestroyWindow(list);
    }

    void CheckProportions(HWND host, wtl::ListView& view) {
        HWND list = CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | LVS_REPORT, 0, 0, 360, 130, host, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(list);
        Insert(list, 0, 1);
        Insert(list, 1, 2, LVCFMT_RIGHT);
        assert(view.Attach(list));
        view.FitColumns(300);
        assert(!(GetWindowLongPtrW(list, GWL_STYLE) & WS_VISIBLE));
        assert(ListView_GetColumnWidth(list, 0) == 100 && ListView_GetColumnWidth(list, 1) == 200);

        // Toggling a trailing column and resizing repeatedly must not compound
        // rounding errors or shrink a column on every insertion.
        for (int i = 0; i < 10; ++i) {
            Insert(list, 2, i ? 75 : 100);
            view.FitColumns(300);
            assert(ListView_GetColumnWidth(list, 2) == 75);
            ListView_DeleteColumn(list, 2);
            view.FitColumns(300);
            view.FitColumns(121);
            view.FitColumns(300);
            assert(ListView_GetColumnWidth(list, 0) == 100 && ListView_GetColumnWidth(list, 1) == 200);
        }
        ListView_SetColumnWidth(list, 0, 200);
        view.FitColumns(320);
        assert(ListView_GetColumnWidth(list, 0) == 160 && ListView_GetColumnWidth(list, 1) == 160);

        /* keep a measured numeric column readable at narrow widths.
        restore the original split when there is enough space again. */
        view.SetColumnMinimums({ 60, 40 });
        view.FitColumns(100);
        assert(ListView_GetColumnWidth(list, 0) == 60 && ListView_GetColumnWidth(list, 1) == 40);
        view.FitColumns(320);
        assert(ListView_GetColumnWidth(list, 0) == 160 && ListView_GetColumnWidth(list, 1) == 160);

        HDITEMW item {};
        item.mask = HDI_FORMAT;
        view.SetSortIndicator(1, true);
        assert(Header_GetItem(ListView_GetHeader(list), 1, &item));
        assert((item.fmt & HDF_SORTDOWN) && (item.fmt & HDF_RIGHT));
        view.SetSortIndicator(-1, false);
        assert(Header_GetItem(ListView_GetHeader(list), 1, &item));
        assert(!(item.fmt & HDF_SORTDOWN) && (item.fmt & HDF_RIGHT));

        view.Detach();
        wtl::ListView replacement;
        assert(replacement.Attach(list));
        DestroyWindow(list);
    }

    void CheckRowPaint() {
        // An empty hover notification must bypass both row and gutter painting.
        // Even a one-pixel invalidation needs both during a real paint.
        using wtl::ListView;
        assert(ListView::BeginRowPaint({}) == CDRF_DODEFAULT);
        assert(ListView::BeginRowPaint({ 0, 24, 300, 24 }) == CDRF_DODEFAULT);
        const auto callbacks = CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
        assert(ListView::BeginRowPaint({ 50, 24, 51, 25 }) == callbacks);
        assert(ListView::BeginRowPaint({ 0, 24, 300, 130 }) == callbacks);
    }

    LRESULT CALLBACK DrawCheckList(HWND host, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        if (message == WM_NOTIFY) {
            const auto* header = reinterpret_cast<NMHDR*>(l);
            if (header->hwndFrom == reinterpret_cast<HWND>(data) && header->code == NM_CUSTOMDRAW) {
                return wtl::ListView::DrawCheckList(*reinterpret_cast<NMCUSTOMDRAW*>(l));
            }
        }
        return DefSubclassProc(host, message, w, l);
    }

    void CheckSelection(HWND host) {
        HWND list = CreateWindowW(WC_LISTVIEWW, L"",
            WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL | LVS_NOCOLUMNHEADER, 0, 0, 200, 90,
            host, nullptr, GetModuleHandleW(nullptr), nullptr);
        assert(list);
        wtl::Theme::ApplyNativeControl(list);
        ListView_SetExtendedListViewStyle(list, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
        Insert(list, 0, 0);
        Damage damage;
        assert(SetWindowSubclass(list, WatchRedraw, 1, reinterpret_cast<DWORD_PTR>(&damage)));
        wtl::ListView view;
        assert(view.Attach(list));
        view.FillColumn(0);
        assert(SetWindowSubclass(host, DrawCheckList, 1, reinterpret_cast<DWORD_PTR>(list)));
        wchar_t label[] = L"Example";
        LVITEMW item {};
        item.mask = LVIF_TEXT;
        item.pszText = label;
        assert(ListView_InsertItem(list, &item) == 0);
        constexpr auto state = LVIS_SELECTED | LVIS_FOCUSED;
        ListView_SetItemState(list, 0, state, state);
        SendMessageW(list, WM_UPDATEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
        RECT row {};
        assert(ListView_GetItemRect(list, 0, &row, LVIR_BOUNDS));
        HDC screen = GetDC(list);
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, 200, 90);
        ReleaseDC(list, screen);
        assert(dc && bitmap);
        auto previous = SelectObject(dc, bitmap);

        // Editing a field must leave the selected row and its edges unchanged.
        for (HWND focus : { list, host }) {
            SetFocus(focus);
            SendMessageW(list, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
            for (int y = row.top; y < row.bottom; ++y) {
                assert(GetPixel(dc, 150, y) == wtl::Theme::Current().selection);
            }
        }
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);

        // A native click invalidates only the column. Repaint the reserved
        // scrollbar space on that row too, leaving other rows alone.
        ValidateRect(list, nullptr);
        row.right = ListView_GetColumnWidth(list, 0);
        InvalidateRect(list, &row, FALSE);
        UpdateWindow(list);
        assert(damage.paint.right == 200 && damage.paint.bottom == row.bottom);
        RemoveWindowSubclass(list, WatchRedraw, 1);
        RemoveWindowSubclass(host, DrawCheckList, 1);
        DestroyWindow(list);
    }

    void CheckGutter(HWND host) {
        HWND list = CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA, 0, 0, 360, 130,
            host, nullptr, GetModuleHandleW(nullptr), nullptr);
        assert(list);
        Insert(list, 0, 100);
        wtl::ListView view;
        assert(view.Attach(list));
        ListView_SetItemCountEx(list, 1, 0);
        UpdateWindow(list);

        RECT row {};
        assert(ListView_GetItemRect(list, 0, &row, LVIR_BOUNDS));
        assert(row.top > 0 && row.bottom < 130);
        HDC screen = GetDC(list);
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bitmap = CreateCompatibleBitmap(screen, 360, 130);
        ReleaseDC(list, screen);
        assert(dc && bitmap);
        auto previous = SelectObject(dc, bitmap);
        // Erasing must not expose a blank strip before the header is ready.
        const HWND header = ListView_GetHeader(list);
        const int middle = row.top / 2;
        constexpr COLORREF marker = RGB(255, 0, 255);
        SetPixelV(dc, 50, middle, marker);
        assert(SendMessageW(header, WM_ERASEBKGND, reinterpret_cast<WPARAM>(dc), 0));
        assert(GetPixel(dc, 50, middle) == marker);
        SendMessageW(header, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT);
        assert(GetPixel(dc, 50, middle) != marker);

        const auto& palette = wtl::Theme::Current();
        if (wtl::Theme::IsDark()) {
            // The offscreen header has one column and a trailing gutter.
            assert(GetPixel(dc, 50, middle) == palette.listHeader);
            assert(GetPixel(dc, 300, middle) == palette.listHeader);
            assert(GetPixel(dc, 99, middle) == palette.listHeaderSeparator);
            assert(palette.listHeader != palette.listHeaderSeparator);
            assert(palette.listHeader != palette.listHeaderHover);
        }
        constexpr COLORREF stripe = RGB(23, 84, 156);
        PatBlt(dc, 0, 0, 360, 130, WHITENESS);
        view.PaintGutter(dc,
            [stripe](int, bool) {
                return stripe;
            },
            { 0, true, 2 });
        // Preserve the header and cell. Extend the row background and drop
        // marker to the right edge, then clear everything below the row.
        assert(GetPixel(dc, 300, 0) == RGB(255, 255, 255));
        assert(GetPixel(dc, 50, row.top) == RGB(255, 255, 255));
        assert(GetPixel(dc, 300, row.top) == stripe);
        assert(GetPixel(dc, 300, row.bottom - 1) == palette.dropBorder);
        assert(GetPixel(dc, 300, row.bottom) == palette.surface);
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
        DestroyWindow(list);
    }
}

int main() {
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_LISTVIEW_CLASSES };
    assert(InitCommonControlsEx(&controls));
    wtl::Theme::Initialize(wtl::Theme::Mode::Dark);
    HWND host = CreateWindowW(L"STATIC", L"", WS_POPUP | WS_CLIPCHILDREN, -32000, -32000, 400, 300, nullptr, nullptr,
        GetModuleHandleW(nullptr), nullptr);
    assert(host);
    ShowWindow(host, SW_SHOWNOACTIVATE);
    wtl::ListView view;
    assert(!view.Attach(host));
    CheckFill(host, view);
    // Destroying a list must release the decorator for reuse.
    CheckProportions(host, view);
    CheckRowPaint();
    CheckSelection(host);
    CheckGutter(host);
    wtl::Theme::SetMode(wtl::Theme::Mode::Light);
    CheckGutter(host);
    DestroyWindow(host);
}
