#include "smart-rule-rows.h"
#include "resources/resources.h"
#include "shared/drawing/buffered-paint.h"
#include "shared/theme/theme.h"
#include <algorithm>

namespace smart {
    namespace {
        void Fill(HDC dc, RECT box, COLORREF color) {
            SetDCBrushColor(dc, color);
            FillRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }

        void Frame(HDC dc, RECT box, COLORREF color) {
            SetDCBrushColor(dc, color);
            FrameRect(dc, &box, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        }

        void Label(HDC dc, RECT box, const std::wstring& text, UINT align = DT_LEFT) {
            DrawTextW(dc, text.c_str(), -1, &box, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX | align);
        }
    }

    void RuleRows::Paint(HDC target) const {
        RECT client {};
        GetClientRect(viewport, &client);
        wtl::PaintBuffered(target, client, [&](HDC dc) {
            // The viewport clips out the native input. Everything else, including
            // the gaps between groups, reaches the screen in a single blit.
            const auto& palette = wtl::Theme::Current();
            Fill(dc, client, wtl::Theme::IsDark() ? palette.background : GetSysColor(COLOR_3DFACE));
            SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(dialog, WM_GETFONT, 0, 0)));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, IsWindowEnabled(viewport) ? palette.foreground : palette.mutedForeground);

            for (int i = first + 1; i < first + visible && i < static_cast<int>(rows.size()); ++i) {
                const int y = (i - first) * rowHeight;
                const int mid = y + rowHeight / 2;
                for (int level = 0; level < rows[i].depth; ++level) {
                    const int x = level * indent + indent / 3;
                    const bool last = i + 1 == rows.size() || rows[i + 1].depth <= level;
                    Fill(dc, { x, y, x + 1, last ? mid + 1 : y + rowHeight }, palette.border);
                    if (level + 1 == rows[i].depth) {
                        Fill(dc, { x, mid, (level + 1) * indent - 2, mid + 1 }, palette.border);
                    }
                }
            }

            for (int i = 0; i < static_cast<int>(cells.size()); ++i) {
                if (Visible(cells[i].row)) {
                    DrawCell(dc, i);
                }
            }
        });
    }

    void RuleRows::DrawCell(HDC dc, int index) const {
        const auto& cell = cells[index];
        const auto* rule = rows[cell.row].rule;
        const auto& palette = wtl::Theme::Current();
        const RECT box = Bounds(cell);
        const int height = box.bottom - box.top;
        const int padding = std::max(2, height / 4);
        const int mid = box.top + height / 2;
        const bool hot = hover == index;
        const bool focused = cursor == index && GetFocus() == viewport;
        const bool button = cell.id == IDC_ADD_RULE || cell.id == IDC_ADD_GROUP || cell.id == IDC_REMOVE_RULE;
        const bool entry = cell.id == IDC_VALUE || cell.id == IDC_DATE || cell.id == IDC_RATING;

        if (cell.id == IDC_NO_RULES) {
            Label(dc, box, cell.label);
            return;
        }

        if (button) {
            Fill(dc, box,
                pressed == index && hot ? palette.controlPressed
                    : hot               ? palette.controlHover
                                        : palette.control);
            if (!wtl::Theme::IsDark()) {
                Frame(dc, box, palette.border);
            }
            Label(dc, box, cell.label, DT_CENTER);
        }
        else if (cell.id == IDC_NEGATE) {
            const int half = height / 3;
            RECT check { box.left, mid - half, box.left + 2 * half, mid + half };
            const bool checked = rule->negations % 2;
            Fill(dc, check, checked ? palette.accent : palette.surface);
            Frame(dc, check, hot || checked ? palette.accent : palette.border);
            if (checked) {
                const auto color = SetTextColor(dc, palette.checkmark);
                Label(dc, check, L"\u2713", DT_CENTER);
                SetTextColor(dc, color);
            }
            RECT text = box;
            text.left = check.right + padding;
            Label(dc, text, cell.label);
        }
        else {
            Fill(dc, box, palette.surface);
            Frame(dc, box, hot ? palette.accent : palette.border);
            RECT text = box;
            text.left += padding;
            text.right -= padding;
            if (cell.id != IDC_VALUE) {
                const int x = box.right - height / 2;
                const int size = std::max(2, height / 6);
                POINT arrow[] { { x - size, mid - size / 2 }, { x + size, mid - size / 2 }, { x, mid + size / 2 + 1 } };
                SelectObject(dc, GetStockObject(NULL_PEN));
                SelectObject(dc, GetStockObject(DC_BRUSH));
                SetDCBrushColor(dc, GetTextColor(dc));
                Polygon(dc, arrow, 3);
                text.right -= height / 2;
            }
            if (cell.id == IDC_VALUE) {
                Label(dc, text, wtl::Wide(rule->value));
                if (!cell.unit.empty()) {
                    RECT unit = box;
                    unit.left = box.right + padding;
                    unit.right = unit.left + height * 3;
                    Label(dc, unit, cell.unit);
                }
            }
            else {
                Label(dc, text, cell.label);
            }
        }

        const bool invalidCell = invalid && invalid == rule && (entry || cell.id == IDC_GROUP);
        if (focused || invalidCell) {
            RECT outline = box;
            InflateRect(&outline, 1, 1);
            Frame(dc, outline, palette.accent);
        }
    }
}
