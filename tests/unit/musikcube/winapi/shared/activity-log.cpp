#include "controls/activity-log.h"
#include "controls/list-position.h"
#undef NDEBUG
#include <cassert>

int main() {
    INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_LISTVIEW_CLASSES };
    assert(InitCommonControlsEx(&controls));
    wtl::ActivityLog log;
    RECT bounds { -32000, -32000, -31500, -31700 };
    assert(log.Create(nullptr, bounds, L"Log test", WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE));
    log.ShowWindow(SW_SHOWNOACTIVATE);
    CListViewCtrl list(FindWindowExW(log, nullptr, WC_LISTVIEWW, nullptr));
    assert(list.IsWindow() && (list.GetStyle() & LVS_OWNERDATA));
    const auto read = [&](int row, int column) {
        wchar_t text[256] {};
        list.GetItemText(row, column, text, static_cast<int>(std::size(text)));
        return std::wstring(text);
    };
    auto append = [&](int index) {
        log.Append(std::to_wstring(index) + L" " + std::wstring(100, L'x'));
    };

    /* new rows follow the end of the log until the reader scrolls up. */
    for (int index = 0; index < 500; ++index) {
        append(index);
    }
    assert(list.GetItemCount() == 500);
    assert(list.GetTopIndex() + list.GetCountPerPage() >= 500);
    assert(read(0, 0).size() == 10 && read(499, 1).find(L"499 ") == 0);

    /* evict enough old rows to force a change of indices while reading. */
    wtl::ListPosition { 350, 0 }.Restore(list);
    list.SetItemState(354, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    list.SetSelectionMark(354);
    const auto top = read(list.GetTopIndex(), 1);
    const auto selected = read(354, 1);
    for (int index = 500; index < 650; ++index) {
        append(index);
    }
    assert(list.GetItemCount() < 650);
    assert(read(list.GetTopIndex(), 1) == top);
    assert(list.GetSelectedCount() == 1);
    assert(read(list.GetNextItem(-1, LVNI_SELECTED), 1) == selected);
    assert(read(list.GetNextItem(-1, LVNI_FOCUSED), 1) == selected);
    assert(read(list.GetSelectionMark(), 1) == selected);
    assert(read(list.GetItemCount() - 1, 1).find(L"649 ") == 0);

    /* a multiline error occupies one row, even when the reader stays above it. */
    log.Append(L"first\r\nsecond\nthird");
    assert(read(list.GetItemCount() - 1, 1) == L"first  second third");
    assert(read(list.GetTopIndex(), 1) == top);
    log.DestroyWindow();
}
