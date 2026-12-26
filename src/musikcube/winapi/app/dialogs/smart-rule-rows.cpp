#include "smart-rule-rows.h"
#include "app/settings/localization.h"
#include "resources/resources.h"
#include "shared/layout/child-layout.h"
#include <algorithm>
#include <commctrl.h>
#include <windowsx.h>

namespace smart {
    namespace {
        constexpr int RowHeight = 20;
        constexpr int MinimumRows = 2;
        constexpr int MaximumRows = 8;
        constexpr int Indent = 12;
        constexpr int MaxInset = 56;

        // Horizontal dialog units, measured from the left of IDC_RULES.
        constexpr int RuleWidth = 430;
        constexpr int NotWidth = 32;
        constexpr int FieldStart = NotWidth + 4;
        constexpr int FieldEnd = 155;
        constexpr int OperatorStart = 159;
        constexpr int OperatorEnd = 251;
        constexpr int ValueStart = 255;
        constexpr int NumberEnd = 345;
        constexpr int ValueEnd = 388;
        constexpr int RemoveStart = 392;
        constexpr int GroupButtonWidth = 44;

        int Pixels(HWND dialog, int units) {
            RECT r { 0, 0, units, 0 };
            MapDialogRect(dialog, &r);
            return r.right;
        }

        std::wstring Unit(mc_predicate_operand_kind kind) {
            if (kind == MC_OPERAND_DAYS) {
                return Localize(L"smart_days");
            }
            return kind == MC_OPERAND_SECONDS ? Localize(L"smart_seconds") : L"";
        }
    }

    void RuleRows::Initialize(HWND parent) {
        dialog = parent;
        viewport = GetDlgItem(dialog, IDC_RULES);
        SetWindowSubclass(viewport, ViewportProc, 1, reinterpret_cast<DWORD_PTR>(this));
    }

    void RuleRows::Populate(Draft& next, const api::TrackPredicateQuerySchema& fields) {
        draft = &next;
        schema = &fields;
        Rebuild(nullptr);
    }

    void RuleRows::Append(Rule& rule, Rule* parent, int depth) {
        rows.push_back({ &rule, parent, depth });
        for (auto& child : rule.children) {
            Append(*child, &rule, depth + 1);
        }
    }

    void RuleRows::Rebuild(Rule* focus) {
        CloseInput();
        invalid = nullptr;
        cursor = -1;
        rows.clear();

        // A standalone SDK predicate needs a header to add a sibling. An
        // unrestricted root already acts as its own empty header.
        const bool standalone = !draft->root->Group() && !draft->Unfiltered();
        if (standalone) {
            rows.push_back({ nullptr, nullptr, 0 });
        }
        Append(*draft->root, nullptr, standalone ? 1 : 0);
        Resize();

        if (focus) {
            for (int i = 0; i < static_cast<int>(cells.size()); ++i) {
                if (rows[cells[i].row].rule == focus && cells[i].id != IDC_NO_RULES && cells[i].id != IDC_NEGATE) {
                    Select(i);
                    break;
                }
            }
        }
    }

    void RuleRows::Resize() {
        if (rows.empty()) {
            return;
        }

        CloseInput();
        RECT unit { 0, 0, 0, RowHeight }, panel {}, outer {};
        MapDialogRect(dialog, &unit);
        rowHeight = unit.bottom;
        GetWindowRect(viewport, &panel);
        GetWindowRect(dialog, &outer);
        MONITORINFO monitor { sizeof(monitor) };
        GetMonitorInfoW(MonitorFromWindow(dialog, MONITOR_DEFAULTTONEAREST), &monitor);
        const int oldHeight = panel.bottom - panel.top;
        const int fixed = outer.bottom - outer.top - oldHeight;
        const int available = (monitor.rcWork.bottom - monitor.rcWork.top - fixed) / rowHeight;
        visible =
            std::clamp(static_cast<int>(rows.size()), MinimumRows, std::clamp(available, MinimumRows, MaximumRows));
        const int delta = visible * rowHeight - oldHeight;
        if (delta) {
            const int height = outer.bottom - outer.top + delta;
            const int top = std::max<int>(monitor.rcWork.top, std::min<int>(outer.top, monitor.rcWork.bottom - height));
            SetWindowPos(dialog, nullptr, outer.left, top, outer.right - outer.left, height,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS | SWP_NOREDRAW);

            // Move the viewport and footer in one batch. Painting intermediate
            // positions can leave old buttons visible behind the last rule.
            wtl::ChildLayout layout(dialog);
            MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&panel), 2);
            layout.Place(viewport, panel.left, panel.top, panel.right - panel.left, visible * rowHeight);
            for (int id : { IDC_MESSAGE, IDC_RELOAD, IDOK, IDCANCEL }) {
                auto control = GetDlgItem(dialog, id);
                RECT r {};
                GetWindowRect(control, &r);
                MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&r), 2);
                layout.Place(control, r.left, r.top + delta, r.right - r.left, r.bottom - r.top);
            }
            layout.Apply();
        }

        int depth = 1;
        for (const auto& row : rows) {
            depth = std::max(depth, row.depth);
        }
        indent = std::min(Pixels(dialog, Indent), Pixels(dialog, MaxInset) / depth);
        Scroll(first);
        Layout();
        if (delta) {
            // Cover the area vacated by the previous footer after a resize.
            RedrawWindow(dialog, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
        }
    }

    void RuleRows::Layout() {
        // Horizontal positions use the same dialog units as the header.
        // Anchor the action columns on the right. Only the field name shrinks
        // when a scrollbar appears or a nested group increases the inset.
        RECT client {};
        GetClientRect(viewport, &client);
        const int shift = client.right - Pixels(dialog, RuleWidth);
        const auto x = [&](int units) {
            return Pixels(dialog, units) + shift;
        };

        cells.clear();
        hover = pressed = -1;
        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
            const auto& row = rows[i];
            const auto* rule = row.rule;
            const int inset = row.depth * indent;
            auto add = [&](int id, int left, int right, std::wstring label, std::wstring unit = {}) {
                const bool button = id == IDC_ADD_RULE || id == IDC_ADD_GROUP || id == IDC_REMOVE_RULE;
                const int pad = button ? 2 : 3;
                RECT box { 0, pad, 0, RowHeight - pad };
                MapDialogRect(dialog, &box);
                box.left = left;
                box.right = right;
                cells.push_back({ i, id, box, std::move(label), std::move(unit) });
            };

            // Insert in reading order so keyboard traversal follows the row.
            const bool header = !rule || (i == 0 && draft->Unfiltered());
            if (!header) {
                add(IDC_NEGATE, inset, inset + Pixels(dialog, NotWidth), Localize(L"smart_not"));
            }
            const int fieldLeft = inset + Pixels(dialog, FieldStart);
            if (header || rule->Group()) {
                if (rule && rule->Group()) {
                    add(IDC_GROUP, fieldLeft, inset + Pixels(dialog, FieldEnd), OperatorName(rule->op));
                }
                else {
                    add(IDC_NO_RULES, inset, inset + Pixels(dialog, FieldEnd),
                        Localize(rule ? L"smart_no_rules" : L"smart_rules"));
                }
                add(IDC_ADD_RULE, inset + Pixels(dialog, OperatorStart),
                    inset + Pixels(dialog, OperatorStart + GroupButtonWidth), Localize(L"smart_add_rule"));
                add(IDC_ADD_GROUP, inset + Pixels(dialog, OperatorEnd - GroupButtonWidth),
                    inset + Pixels(dialog, OperatorEnd), Localize(L"smart_add_group"));
                if (!rule || !rule->Group()) {
                    continue;
                }
            }
            else if (rule->op == MC_PRED_MATCH_ALL) {
                add(IDC_NO_RULES, fieldLeft, x(FieldEnd), Localize(L"all_tracks"));
            }
            else {
                add(IDC_FIELD, fieldLeft, x(FieldEnd), FieldName(rule->field));
                add(IDC_OPERATOR, x(OperatorStart), x(OperatorEnd), OperatorName(rule->op));

                const auto* test = schema->FindTest(rule->field, rule->op);
                if (test && test->operand == MC_OPERAND_RATING) {
                    const auto number = Number(rule->value);
                    add(IDC_RATING, x(ValueStart), x(ValueEnd), number ? Rating(*number) : L"");
                }
                else if (test && test->operand == MC_OPERAND_UTC_SECONDS) {
                    add(IDC_DATE, x(ValueStart), x(ValueEnd), DateLabel(rule->value));
                }
                else if (test && test->operand != MC_OPERAND_NONE) {
                    auto unit = Unit(test->operand);
                    const auto right = unit.empty() ? x(ValueEnd) : x(NumberEnd);
                    add(IDC_VALUE, x(ValueStart), right, {}, std::move(unit));
                }
            }

            if (i > 0) {
                add(IDC_REMOVE_RULE, x(RemoveStart), x(RuleWidth), Localize(L"remove"));
            }
        }
        InvalidateRect(viewport, nullptr, FALSE);
    }

    bool RuleRows::Visible(int row) const {
        return row == 0 || (row > first && row < first + visible);
    }

    RECT RuleRows::Bounds(const Cell& cell) const {
        RECT box = cell.bounds;
        OffsetRect(&box, 0, cell.row ? (cell.row - first) * rowHeight : 0);
        return box;
    }

    int RuleRows::HitTest(POINT point) const {
        for (int i = 0; i < static_cast<int>(cells.size()); ++i) {
            const auto& cell = cells[i];
            if (cell.id != IDC_NO_RULES && Visible(cell.row)) {
                const auto box = Bounds(cell);
                if (PtInRect(&box, point)) {
                    return i;
                }
            }
        }
        return -1;
    }

    void RuleRows::Scroll(int position) {
        if (rows.empty()) {
            return;
        }
        // Row zero stays pinned. The scroll range describes its siblings
        // and descendants, in whole rows, even when no scrollbar is needed.
        SCROLLINFO info { sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
        info.nMax = std::max(0, static_cast<int>(rows.size()) - 2);
        info.nPage = visible - 1;
        info.nPos = position;
        const int next = SetScrollInfo(viewport, SB_VERT, &info, TRUE);
        if (next != first) {
            CloseInput();
            first = next;
            hover = pressed = -1;
            InvalidateRect(viewport, nullptr, FALSE);
        }
    }

    void RuleRows::Reveal(int row) {
        if (row > 0 && row <= first) {
            Scroll(row - 1);
        }
        else if (row >= first + visible) {
            Scroll(row - visible + 1);
        }
    }

    bool RuleRows::Wheel(WPARAM wheel, LPARAM point) {
        RECT panel {};
        GetWindowRect(viewport, &panel);
        if (!PtInRect(&panel, { GET_X_LPARAM(point), GET_Y_LPARAM(point) })) {
            return false;
        }
        wheelDelta += GET_WHEEL_DELTA_WPARAM(wheel);
        const int steps = wheelDelta / WHEEL_DELTA;
        wheelDelta %= WHEEL_DELTA;
        if (steps && rows.size() > static_cast<size_t>(visible)) {
            UINT lines = 3;
            SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
            Scroll(first - steps * (lines == WHEEL_PAGESCROLL ? visible - 1 : static_cast<int>(lines)));
        }
        return true;
    }

    void RuleRows::MarkInvalid(const Rule* rule) {
        if (invalid != rule) {
            invalid = rule;
            InvalidateRect(viewport, nullptr, FALSE);
        }
    }

    void RuleRows::Notify() {
        InvalidateRect(viewport, nullptr, FALSE);
        SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(IDC_RULES, EN_CHANGE), reinterpret_cast<LPARAM>(viewport));
    }

    void RuleRows::Select(int index) {
        CloseInput();
        cursor = index;
        if (index >= 0) {
            Reveal(cells[index].row);
        }
        InvalidateRect(viewport, nullptr, FALSE);
    }

    void RuleRows::Advance(int direction) {
        int index = cursor;
        if (index < 0 && direction < 0) {
            index = static_cast<int>(cells.size());
        }

        do {
            index += direction;
            if (index < 0 || index >= static_cast<int>(cells.size())) {
                Select(-1);
                const HWND next = GetNextDlgTabItem(dialog, viewport, direction < 0);
                SendMessageW(dialog, WM_NEXTDLGCTL, reinterpret_cast<WPARAM>(next), TRUE);
                return;
            }
        } while (cells[index].id == IDC_NO_RULES);

        Select(index);
        if (cells[index].id == IDC_VALUE) {
            OpenInput(cells[index], nullptr);
        }
    }

    void RuleRows::Activate(int index, const POINT* point) {
        if (index < 0 || index >= static_cast<int>(cells.size())) {
            return;
        }
        Reveal(cells[index].row);
        const auto& cell = cells[index];
        const auto row = rows[cell.row];
        auto* rule = row.rule;

        switch (cell.id) {
            case IDC_ADD_RULE:
            case IDC_ADD_GROUP: {
                auto* parent = rule && rule->Group() ? rule : nullptr;
                auto* added = draft->Add(parent, cell.id == IDC_ADD_GROUP, *schema);
                Rebuild(added);
                break;
            }
            case IDC_REMOVE_RULE:
                Rebuild(draft->Remove(row.parent, rule));
                break;
            case IDC_NEGATE:
                rule->negations = !(rule->negations % 2);
                break;
            default:
                OpenInput(cell, point);
                return;
        }
        Notify();
    }

    LRESULT CALLBACK RuleRows::ViewportProc(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& pane = *reinterpret_cast<RuleRows*>(data);
        if (message == WM_NCHITTEST || message == WM_NCLBUTTONDOWN || message == WM_NCLBUTTONDBLCLK) {
            // STATIC normally passes pointer hits to the parent, including
            // hits on its own scrollbar. Let Windows hit-test and track it.
            return DefWindowProcW(window, message, w, l);
        }
        if (message == WM_ERASEBKGND) {
            return 1;
        }
        if (message == WM_PAINT) {
            PAINTSTRUCT paint {};
            auto dc = BeginPaint(window, &paint);
            pane.Paint(dc);
            EndPaint(window, &paint);
            return 0;
        }
        if (message == WM_PRINTCLIENT) {
            pane.Paint(reinterpret_cast<HDC>(w));
            return 0;
        }
        if (message == WM_COMMAND && pane.InputChanged(reinterpret_cast<HWND>(l), HIWORD(w))) {
            return 0;
        }
        if (message == WM_NOTIFY && pane.date && pane.active == pane.date) {
            pane.DateChanged(*reinterpret_cast<const NMHDR*>(l));
        }
        if (message == WM_CTLCOLOREDIT || message == WM_CTLCOLORLISTBOX || message == WM_CTLCOLORSTATIC) {
            return SendMessageW(pane.dialog, message, w, l);
        }
        if (message == WM_ENABLE && !w) {
            pane.CloseInput();
        }
        if (message == WM_GETDLGCODE) {
            const bool activate = w == VK_RETURN || w == VK_F4 || w == VK_SPACE;
            return DLGC_WANTARROWS | DLGC_WANTTAB | DLGC_WANTCHARS | (activate ? DLGC_WANTMESSAGE : 0);
        }
        if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE) {
            if (message == WM_SETFOCUS && pane.cursor < 0 && !pane.cells.empty()) {
                const bool backwards = GetKeyState(VK_SHIFT) < 0;
                pane.cursor = backwards ? static_cast<int>(pane.cells.size()) - 1 : 0;
                if (pane.cells[pane.cursor].id == IDC_NO_RULES) {
                    ++pane.cursor;
                }
                pane.Reveal(pane.cells[pane.cursor].row);
            }
            InvalidateRect(window, nullptr, FALSE);
        }
        if (message == WM_KEYDOWN) {
            if (w == VK_TAB || w == VK_LEFT || w == VK_RIGHT) {
                const bool back = w == VK_LEFT || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0);
                pane.Advance(back ? -1 : 1);
                return 0;
            }
            if (w == VK_SPACE || w == VK_RETURN || w == VK_F4) {
                pane.Activate(pane.cursor);
                return 0;
            }
            if ((w == VK_UP || w == VK_DOWN) && pane.cursor >= 0) {
                const auto& from = pane.cells[pane.cursor];
                const int row = from.row + (w == VK_DOWN ? 1 : -1);
                int next = -1;
                for (int i = 0; i < static_cast<int>(pane.cells.size()); ++i) {
                    const auto& cell = pane.cells[i];
                    if (cell.row == row && cell.id != IDC_NO_RULES && (next < 0 || cell.id == from.id)) {
                        next = i;
                    }
                }
                if (next >= 0) {
                    pane.Select(next);
                }
                return 0;
            }
        }
        if (message == WM_CHAR && w > L' ' && pane.cursor >= 0 && pane.cells[pane.cursor].id == IDC_VALUE) {
            pane.Activate(pane.cursor);
            if (pane.active) {
                SendMessageW(pane.active, message, w, l);
            }
            return 0;
        }
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
            POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
            const int index = pane.HitTest(point);
            SetFocus(window);
            if (index >= 0) {
                pane.Select(index);
                pane.pressed = index;
                SetCapture(window);
            }
            return 0;
        }
        if (message == WM_LBUTTONUP && GetCapture() == window) {
            const int index = pane.pressed;
            ReleaseCapture();
            POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
            if (index >= 0 && index == pane.HitTest(point)) {
                pane.Activate(index, &point);
            }
            return 0;
        }
        if (message == WM_CAPTURECHANGED) {
            pane.pressed = -1;
            InvalidateRect(window, nullptr, FALSE);
        }
        if (message == WM_MOUSEMOVE || message == WM_MOUSELEAVE) {
            const int next = message == WM_MOUSELEAVE ? -1 : pane.HitTest({ GET_X_LPARAM(l), GET_Y_LPARAM(l) });
            if (next != pane.hover) {
                pane.hover = next;
                TRACKMOUSEEVENT track { sizeof(track), TME_LEAVE, window };
                if (next >= 0) {
                    TrackMouseEvent(&track);
                }
                InvalidateRect(window, nullptr, FALSE);
            }
            return 0;
        }
        if (message == WM_VSCROLL) {
            int next = pane.first;
            switch (LOWORD(w)) {
                case SB_LINEUP:
                    --next;
                    break;
                case SB_LINEDOWN:
                    ++next;
                    break;
                case SB_PAGEUP:
                    next -= pane.visible - 1;
                    break;
                case SB_PAGEDOWN:
                    next += pane.visible - 1;
                    break;
                case SB_THUMBPOSITION:
                case SB_THUMBTRACK:
                    next = HIWORD(w);
                    break;
                case SB_TOP:
                    next = 0;
                    break;
                case SB_BOTTOM:
                    next = static_cast<int>(pane.rows.size());
                    break;
                default:
                    return 0;
            }
            pane.Scroll(next);
            return 0;
        }
        if (message == WM_MOUSEWHEEL && pane.Wheel(w, l)) {
            return 0;
        }
        return DefSubclassProc(window, message, w, l);
    }

}
