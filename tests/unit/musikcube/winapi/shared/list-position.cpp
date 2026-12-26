#include "controls/list-position.h"
#undef NDEBUG
#include <cassert>

int main() {
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_LISTVIEW_CLASSES };
    assert(InitCommonControlsEx(&controls));
    HWND host = CreateWindowW(L"STATIC", nullptr, WS_POPUP, 0, 0, 400, 300, nullptr, nullptr, nullptr, nullptr);
    assert(host);
    HWND list = CreateWindowW(WC_LISTVIEWW, nullptr, WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA, 0, 0, 300, 240,
        host, nullptr, nullptr, nullptr);
    assert(list);
    LVCOLUMNW column {};
    column.mask = LVCF_WIDTH;
    column.cx = 700;
    assert(ListView_InsertColumn(list, 0, &column) == 0);
    ListView_SetItemCountEx(list, 10000, 0);

    // Two tabs share the same native control. Restoring a row must place it
    // at the top, even if it is already visible somewhere within the page.
    const wtl::ListPosition first { 327, 54 };
    first.Restore(list);
    const auto saved = wtl::ListPosition::Capture(list);
    assert(saved.top == first.top && saved.left == first.left);
    const wtl::ListPosition second { 329, 0 };
    second.Restore(list);
    assert(ListView_GetTopIndex(list) == second.top);
    assert(GetScrollPos(list, SB_HORZ) == 0);

    // A new virtual result starts empty, then publishes its final row count.
    ListView_SetItemCountEx(list, 0, 0);
    ListView_SetItemCountEx(list, 10000, LVSICF_NOSCROLL);
    saved.Restore(list);
    assert(ListView_GetTopIndex(list) == saved.top);
    assert(GetScrollPos(list, SB_HORZ) == saved.left);

    // The old top row might no longer exist. Show the final page instead.
    ListView_SetItemCountEx(list, 80, 0);
    saved.Restore(list);
    assert(ListView_GetTopIndex(list) == 80 - ListView_GetCountPerPage(list));
    ListView_SetItemCountEx(list, 0, 0);
    saved.Restore(list);
    assert(ListView_GetItemCount(list) == 0);
    DestroyWindow(host);
}
