#pragma once
#include "smart-rules.h"
#include "shared/controls/dialog-input.h"
#include "shared/text/encoding.h"

namespace smart {
    struct DialogControls {
        HWND window = nullptr;
        HWND Control(int id) const { return GetDlgItem(window, id); }
        void Show(int id, bool show) { ShowWindow(Control(id), show ? SW_SHOWNA : SW_HIDE); }
        void Enable(int id, bool enabled) { EnableWindow(Control(id), enabled); }
        void Set(int id, const std::wstring& text) { SetDlgItemTextW(window, id, text.c_str()); }
        std::string Text(int id) const { return wtl::Utf8(wtl::DialogText(window, id)); }

        int Choice(int id) const {
            auto index = SendDlgItemMessageW(window, id, CB_GETCURSEL, 0, 0);
            return static_cast<int>(SendDlgItemMessageW(window, id, CB_GETITEMDATA, index, 0));
        }
    };

    // The viewport draws the whole tree. Only the cell being edited needs
    // a native control, and the same editor can serve any row of that type.
    class RuleRows {
    public:
        void Initialize(HWND dialog);
        void Populate(Draft& draft, const api::TrackPredicateQuerySchema& schema);
        bool Wheel(WPARAM wheel, LPARAM point);
        void MarkInvalid(const Rule* rule);
        void Resize();

    private:
        struct Row {
            Rule* rule;
            Rule* parent;
            int depth;
        };

        // Cells are in tab order. Bounds are relative to the row, so scrolling
        // changes only the origin used for painting and hit testing.
        struct Cell {
            int row;
            int id;
            RECT bounds;
            std::wstring label;
            std::wstring unit;
            int unitRight = 0;
        };

        static LRESULT CALLBACK InputProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        static LRESULT CALLBACK ViewportProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        void Append(Rule& rule, Rule* parent, int depth);
        void Rebuild(Rule* focus);
        void Layout();
        void Scroll(int position);
        void Reveal(int row);
        bool Visible(int row) const;
        RECT Bounds(const Cell& cell) const;
        int HitTest(POINT point) const;
        void Paint(HDC target) const;
        void DrawCell(HDC dc, int index) const;

        void Select(int index);
        void Advance(int direction);
        void Activate(int index, const POINT* point = nullptr);
        void Notify();
        static std::wstring FieldName(const std::string& key);
        static std::wstring OperatorName(mc_predicate_op op);
        static std::wstring Rating(int64_t stars);
        static std::wstring DateLabel(const std::string& value);

        void DateChanged(const NMHDR& header);
        void OpenInput(const Cell& cell, const POINT* point);
        void FillChoices(const Cell& cell, const Rule& rule);
        void Choose(int choice);
        void CloseInput();
        bool InputChanged(HWND input, int code);

        HWND dialog = nullptr;
        HWND viewport = nullptr;
        HWND combo = nullptr;
        HWND edit = nullptr;
        HWND date = nullptr;
        HWND active = nullptr;
        Draft* draft = nullptr;
        const api::TrackPredicateQuerySchema* schema = nullptr;
        std::vector<Row> rows;
        std::vector<Cell> cells;
        const Rule* invalid = nullptr;
        int cursor = -1;
        int hover = -1;
        int pressed = -1;
        int first = 0;
        int visible = 0;
        int rowHeight = 0;
        int wheelDelta = 0;
        int indent = 0;
    };
}
