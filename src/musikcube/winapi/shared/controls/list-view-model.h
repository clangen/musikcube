#pragma once
#include <windows.h>
#include <commctrl.h>
#include <initializer_list>
#include <string>
#include <vector>

namespace wtl {
    /* for a Unicode report control created with LVS_OWNERDATA. the host owns
    the model and forwards notifications for this list on its UI thread. */
    class ListViewModel {
    public:
        enum class RefreshMode {
            Replace = LVSICF_NOSCROLL,
            Append = LVSICF_NOSCROLL | LVSICF_NOINVALIDATEALL,
            Reset = 0,
        };

        virtual ~ListViewModel() = default;

        virtual int Count() const = 0;
        virtual std::wstring Text(int row, int column) const = 0;

        /* replace keeps the scroll position. append also keeps existing
        rows painted. reset lets the control adjust the scroll position. */
        bool Refresh(HWND list, RefreshMode mode = RefreshMode::Replace) const;
        LRESULT Notify(NMHDR& notification, BOOL& handled);

    protected:
        struct Row {
            /* map a column index to its current position after reordering
            or scrolling. the returned rectangle is in list coordinates. */
            RECT Cell(int column) const;

            HWND window;
            HWND header;
            HDC dc;
            RECT bounds;
            int index;
            bool selected;
        };

        /* Windows draws the text and selection first in these columns.
        return empty text for cells that only need a graphic. */
        explicit ListViewModel(std::initializer_list<int> customColumns = {})
        : columns(customColumns) {}

        /* the inclusive hint is advisory. `Text()` and drawing must handle
        uncached rows without waiting for I/O. */
        virtual void Prefetch(int first, int last) {}

        /* return true to replace an entire row, including its cells. */
        virtual bool DrawRow(const Row&) const { return false; }

        /* draw over a native cell. column indices survive header reordering. */
        virtual void DrawCell(const Row&, int column, RECT cell) const {}

        /* fill any space outside the rows after the last item is painted.
        this also runs when the list is empty. */
        virtual void DrawGutter(HWND list, HDC dc) const {}

    private:
        LRESULT Paint(const NMLVCUSTOMDRAW& draw) const;

        std::vector<int> columns;
    };
}
