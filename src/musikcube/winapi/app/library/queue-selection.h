#pragma once
#include <windows.h>
#include <commctrl.h>
#include <cstdint>
#include <unordered_set>

/* the queue entries are unchanged. use the original position of each
occurrence so that duplicate track IDs remain distinguishable. */
template<typename Order> void RemapQueueSelection(HWND list, const Order& before, const Order& after) {
    const auto source = [&before](int row) {
        return row < 0 ? SIZE_MAX : before.SourceRow(row);
    };
    auto focused = source(ListView_GetNextItem(list, -1, LVNI_FOCUSED));
    auto anchor = source(ListView_GetSelectionMark(list));
    std::unordered_set<size_t> selected;
    for (int row = -1; (row = ListView_GetNextItem(list, row, LVNI_SELECTED)) >= 0;) {
        selected.insert(source(row));
    }

    ListView_SetItemState(list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetSelectionMark(list, -1);
    const int count = ListView_GetItemCount(list);
    for (int row = 0; row < count; ++row) {
        if (selected.empty() && focused == SIZE_MAX && anchor == SIZE_MAX) {
            break;
        }
        const auto position = after.SourceRow(row);
        UINT state = selected.erase(position) ? LVIS_SELECTED : 0;
        if (position == focused) {
            state |= LVIS_FOCUSED;
            focused = SIZE_MAX;
        }
        if (state) {
            ListView_SetItemState(list, row, state, state);
        }
        if (position == anchor) {
            ListView_SetSelectionMark(list, row);
            anchor = SIZE_MAX;
        }
    }
}
