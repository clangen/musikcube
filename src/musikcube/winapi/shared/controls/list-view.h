#pragma once

#include <windows.h>
#include <commctrl.h>
#include <functional>
#include <vector>

namespace wtl {
    // Decorate an existing report view, including controls created by a dialog
    // template. Keep this object on the control's UI thread.
    class ListView {
    public:
        ListView() = default;
        ~ListView();
        ListView(const ListView&) = delete;
        ListView& operator=(const ListView&) = delete;

        bool Attach(HWND list);
        void Detach();
        static void ApplyTheme(HWND list);
        void SetSortIndicator(int column, bool descending);

        // A flexible column fills the space left by its siblings before the
        // resize preview is captured. A single-column list uses FillColumn(0).
        void FillColumn(int column);

        // For a table, call after layout (once at the end of a live resize).
        // Existing widths determine the proportions until the user edits them.
        void SetColumnMinimums(std::vector<int> widths);
        void FitColumns(int available);
        static int HeaderWidth(HWND header, const wchar_t* text);
        int FittedWidth() const { return fittedWidth; }

        // Async data may arrive after the reader has scrolled elsewhere.
        void RedrawVisible(size_t first, size_t count) const;

        struct DropMarker {
            int row = -1;
            bool after = false;
            int thickness = 0;
        };
        using RowColor = std::function<COLORREF(int row, bool selected)>;

        // Return this from CDDS_PREPAINT when painting your own rows.
        static LRESULT BeginRowPaint(const RECT& bounds);

        // Forward NM_CUSTOMDRAW for a single-column report with LVS_EX_CHECKBOXES.
        static LRESULT DrawCheckList(const NMCUSTOMDRAW& draw);

        // For custom rows, finish each item with the focus and drop indicators.
        // At CDDS_POSTPAINT, extend the same drawing past the last column.
        static void FinishRow(HWND list, HDC dc, RECT line, int row, bool selected, DropMarker marker);
        void PaintGutter(HDC dc, const RowColor& rowColor, DropMarker marker) const;
        static void PaintEmptyArea(HWND list, HDC dc, int contentTop = 0);

    private:
        static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        void ResizeColumn(int width = -1);
        RECT Gutter() const;

        HWND window = nullptr;
        int fill = -1;
        bool sizing = false;
        int fittedWidth = 0, fittedCount = 0;
        std::vector<int> proportions, appliedWidths, minimumWidths;
    };
}
