#pragma once
#include <windows.h>
#include <commctrl.h>
#include <algorithm>

namespace wtl {
    // Report views scroll vertically in whole rows. Retaining the row index
    // keeps the same first item visible when the font or monitor changes.
    struct ListPosition {
        int top = 0;
        int left = 0;

        static ListPosition Capture(HWND list) {
            return { std::max(0, ListView_GetTopIndex(list)), GetScrollPos(list, SB_HORZ) };
        }

        void Restore(HWND list) const {
            const int count = ListView_GetItemCount(list);
            if (!count) {
                return;
            }

            // Jump to the correct page first. This bounds the final pixel
            // delta even for very large virtual lists. Windows clamps the
            // last page when the result shrinks or the viewport grows.
            const int row = std::clamp(top, 0, count - 1);
            ListView_EnsureVisible(list, row, FALSE);
            RECT bounds {};
            if (ListView_GetItemRect(list, row, &bounds, LVIR_BOUNDS)) {
                const int rows = row - ListView_GetTopIndex(list);
                const int dx = left - GetScrollPos(list, SB_HORZ);
                ListView_Scroll(list, dx, rows * (bounds.bottom - bounds.top));
            }
        }
    };
}
