#include "smart-rule-rows.h"
#include "app/settings/localization.h"
#include "resources/resources.h"
#include "shared/layout/measure.h"
#include "shared/theme/theme.h"
#include <commctrl.h>

namespace smart {
    namespace {
        constexpr int DropDownRows = 10;

        bool IsChoice(int id) {
            return id == IDC_FIELD || id == IDC_OPERATOR || id == IDC_GROUP || id == IDC_RATING;
        }

        void DateFormat(HWND input, bool hasDate) {
            const auto label = L"'" + Localize(L"smart_choose_date") + L"'";
            DateTime_SetFormat(input, hasDate ? L"yyyy-MM-dd HH:mm:ss" : label.c_str());
        }

        constexpr int64_t WindowsEpoch = 11644473600;
        constexpr int64_t TicksPerSecond = 10000000;

        bool LocalDate(std::string_view value, SYSTEMTIME& local) {
            auto seconds = smart::Number(value);
            if (!seconds || *seconds < -WindowsEpoch || *seconds > INT64_MAX / TicksPerSecond - WindowsEpoch) {
                return false;
            }
            ULARGE_INTEGER ticks {};
            ticks.QuadPart = (*seconds + WindowsEpoch) * TicksPerSecond;
            FILETIME file { ticks.LowPart, ticks.HighPart };
            SYSTEMTIME utc {};
            return FileTimeToSystemTime(&file, &utc) && SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
        }

        std::string Timestamp(const SYSTEMTIME& local) {
            SYSTEMTIME utc {};
            FILETIME file {};
            if (!TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc) || !SystemTimeToFileTime(&utc, &file)) {
                return {};
            }
            ULARGE_INTEGER ticks {};
            ticks.LowPart = file.dwLowDateTime;
            ticks.HighPart = file.dwHighDateTime;
            return std::to_string(static_cast<int64_t>(ticks.QuadPart / TicksPerSecond) - WindowsEpoch);
        }

    }

    std::wstring RuleRows::FieldName(const std::string& key) {
        if (key.compare(0, 4, "tag:") == 0) {
            return wtl::Wide(key);
        }
        auto name = wtl::Wide(key);
        auto translated = Localize(name);
        return translated.empty() ? name : translated;
    }

    std::wstring RuleRows::OperatorName(mc_predicate_op op) {
        static const wchar_t* labels[] = { L"smart_group_all", L"smart_group_any", L"smart_not", L"all_tracks",
            L"smart_is", L"smart_contains", L"smart_starts", L"smart_missing", L"smart_lt", L"smart_le", L"smart_gt",
            L"smart_ge", L"smart_before", L"smart_from", L"smart_recent", L"smart_older" };
        return size_t(op) < std::size(labels) ? Localize(labels[op]) : Localize(L"unknown");
    }

    std::wstring RuleRows::Rating(int64_t stars) {
        if (stars < 0 || stars > 5) {
            return {};
        }
        return stars ? std::wstring(static_cast<size_t>(stars), L'\u2605') : Localize(L"smart_unrated");
    }

    std::wstring RuleRows::DateLabel(const std::string& value) {
        SYSTEMTIME local {};
        if (!LocalDate(value, local)) {
            return Localize(L"smart_choose_date");
        }
        wchar_t text[32] {};
        swprintf_s(text, L"%04u-%02u-%02u %02u:%02u:%02u", local.wYear, local.wMonth, local.wDay, local.wHour,
            local.wMinute, local.wSecond);
        return text;
    }

    void RuleRows::FillChoices(const Cell& cell, const Rule& rule) {
        wtl::ComboBoxUpdate choices(combo);
        if (cell.id == IDC_GROUP) {
            for (auto op : { MC_PRED_ALL, MC_PRED_ANY }) {
                choices.Add(OperatorName(op), op, rule.op == op);
            }
        }
        else if (cell.id == IDC_FIELD) {
            int index = 0;
            bool found = false;
            for (const auto& field : schema->fields) {
                choices.Add(FieldName(field.key), index++, field.key == rule.field);
                found |= field.key == rule.field;
            }

            // A saved custom tag can outlive the last track that used it.
            if (!found) {
                choices.Add(FieldName(rule.field), -1, true);
            }
        }
        else if (cell.id == IDC_OPERATOR) {
            for (const auto& test : schema->TestsFor(rule.field)) {
                choices.Add(OperatorName(test.op), test.op, test.op == rule.op);
            }
        }
        else if (const auto* test = schema->FindTest(rule.field, rule.op)) {
            const auto rating = Number(rule.value);
            for (int stars = 0; stars <= 5; ++stars) {
                if (stars >= test->minimum && stars <= test->maximum) {
                    choices.Add(Rating(stars), stars, rating == stars);
                }
            }
        }
    }

    void RuleRows::OpenInput(const Cell& cell, const POINT* point) {
        auto& rule = *rows[cell.row].rule;
        const auto box = Bounds(cell);
        const bool choice = IsChoice(cell.id);
        const bool timestamp = cell.id == IDC_DATE;
        HWND& input = choice ? combo : timestamp ? date : edit;
        const int height = choice ? DropDownRows * rowHeight : box.bottom - box.top;

        // Keep at most one instance of each native editor. Populate controls
        // before assigning active so setup notifications never mutate the rule.
        if (!input) {
            const auto name = choice ? WC_COMBOBOXW : timestamp ? DATETIMEPICK_CLASSW : WC_EDITW;
            const DWORD style = choice ? CBS_DROPDOWNLIST | WS_VSCROLL
                : timestamp            ? DTS_SHOWNONE
                                       : ES_AUTOHSCROLL | WS_BORDER;
            input = CreateWindowExW(0, name, L"", WS_CHILD | style, box.left, box.top, box.right - box.left, height,
                viewport, reinterpret_cast<HMENU>(static_cast<INT_PTR>(cell.id)), GetModuleHandleW(nullptr), nullptr);
            if (!input) {
                return;
            }
            wtl::Theme::ApplyNativeControl(input);
            SetWindowSubclass(input, InputProc, 1, reinterpret_cast<DWORD_PTR>(this));
        }

        SetWindowLongPtrW(input, GWLP_ID, cell.id);
        SendMessageW(input, WM_SETFONT, SendMessageW(dialog, WM_GETFONT, 0, 0), FALSE);
        SetWindowPos(input, HWND_TOP, box.left, box.top, box.right - box.left, height, SWP_NOACTIVATE);
        if (choice) {
            FillChoices(cell, rule);
            wtl::FitComboDropDown(input);
        }
        else if (timestamp) {
            SYSTEMTIME local {};
            const bool valid = LocalDate(rule.value, local);
            DateTime_SetSystemtime(date, valid ? GDT_VALID : GDT_NONE, &local);
            DateFormat(date, valid);
        }
        else {
            SetWindowTextW(edit, wtl::Wide(rule.value).c_str());
        }

        active = input;
        ShowWindow(input, SW_SHOWNA);
        SetFocus(input);
        if (choice) {
            SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
        }
        else if (point) {
            // Forward the first click so it can place the caret or open the
            // calendar without asking the user to click the same field twice.
            POINT local = *point;
            MapWindowPoints(viewport, input, &local, 1);
            const auto location = MAKELPARAM(local.x, local.y);
            SendMessageW(input, WM_LBUTTONDOWN, MK_LBUTTON, location);
            SendMessageW(input, WM_LBUTTONUP, 0, location);
        }
        else if (!timestamp) {
            SendMessageW(edit, EM_SETSEL, 0, -1);
        }
    }

    void RuleRows::CloseInput() {
        // Hiding a dropdown can synchronously notify the parent again.
        const auto input = std::exchange(active, nullptr);
        if (!input) {
            return;
        }
        if (input == combo) {
            SendMessageW(input, CB_SHOWDROPDOWN, FALSE, 0);
        }
        if (GetFocus() == input) {
            SetFocus(viewport);
        }
        ShowWindow(input, SW_HIDE);
        InvalidateRect(viewport, nullptr, FALSE);
    }

    void RuleRows::Choose(int choice) {
        const auto& cell = cells[cursor];
        auto& rule = *rows[cell.row].rule;
        switch (cell.id) {
            case IDC_GROUP:
                rule.op = static_cast<mc_predicate_op>(choice);
                break;
            case IDC_FIELD:
                if (choice < 0 || schema->fields.at(choice).key == rule.field) {
                    return;
                }
                rule.SetField(*schema, schema->fields[choice].key);
                break;
            case IDC_OPERATOR:
                rule.SetTest(*schema, static_cast<mc_predicate_op>(choice));
                break;
            case IDC_RATING:
                rule.value = std::to_string(choice);
                break;
        }

        // The selected cell stays put. The controls to its right may need a
        // different editor or no operand at all.
        Layout();
        Notify();
    }

    bool RuleRows::InputChanged(HWND input, int code) {
        if (!active || input != active || cursor < 0) {
            return false;
        }
        if (input == combo && code == CBN_SELENDOK) {
            const auto index = SendMessageW(input, CB_GETCURSEL, 0, 0);
            if (index != CB_ERR) {
                Choose(static_cast<int>(SendMessageW(input, CB_GETITEMDATA, index, 0)));
            }
        }
        else if (input == combo && (code == CBN_CLOSEUP || code == CBN_KILLFOCUS)) {
            CloseInput();
        }
        else if (input == edit && code == EN_CHANGE) {
            rows[cells[cursor].row].rule->value = wtl::Utf8(wtl::DialogText(viewport, IDC_VALUE));
            Notify();
        }
        else if (input == edit && code == EN_KILLFOCUS) {
            CloseInput();
        }
        return true;
    }

    LRESULT CALLBACK RuleRows::InputProc(HWND input, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& pane = *reinterpret_cast<RuleRows*>(data);
        if (message == WM_GETDLGCODE && (w == VK_TAB || w == VK_ESCAPE)) {
            return DLGC_WANTMESSAGE;
        }
        if (message == WM_KEYDOWN && (w == VK_TAB || w == VK_ESCAPE)) {
            if (input == pane.date && DateTime_GetMonthCal(input)) {
                return DefSubclassProc(input, message, w, l);
            }
            pane.CloseInput();
            if (w == VK_TAB) {
                pane.Advance(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
            }
            return 0;
        }
        if (message == WM_MOUSEWHEEL && input != pane.combo && pane.Wheel(w, l)) {
            return 0;
        }
        return DefSubclassProc(input, message, w, l);
    }

    void RuleRows::DateChanged(const NMHDR& header) {
        if (header.hwndFrom != date || active != date) {
            return;
        }
        if (header.code == DTN_DATETIMECHANGE) {
            const auto& change = reinterpret_cast<const NMDATETIMECHANGE&>(header);
            auto& rule = *rows[cells[cursor].row].rule;
            const bool hadDate = !rule.value.empty();
            const bool hasDate = change.dwFlags == GDT_VALID;
            rule.value = hasDate ? Timestamp(change.st) : std::string();
            cells[cursor].label = DateLabel(rule.value);
            if (hadDate != hasDate) {
                DateFormat(date, hasDate);
            }
            Notify();
        }
        else if (header.code == NM_KILLFOCUS && !DateTime_GetMonthCal(date)) {
            CloseInput();
        }
    }
}
