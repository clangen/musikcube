#include "resources/resources.h"
#include "../../../shared/advanced-settings.h"
#include "shared/controls/dialog-input.h"
#include "shared/theme/caption-theme.h"
#include "shared/layout/window-placement.h"
#include "shared/layout/measure.h"
#include "app/settings/localization.h"
#include <windows.h>
#include <commctrl.h>
#include <windowsx.h>
#include <musikcore/musikcore.hpp>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <iomanip>
#include <sstream>
#include "shared/text/encoding.h"

namespace api = musik::core::api;
namespace {
    constexpr int Editor = 3000, Viewport = IDC_PLUGIN_VIEWPORT, Scrollbar = IDC_PLUGIN_SCROLLBAR;

    // Dialog units match the picker and footer in configuration.rcinc. Each extra
    // setting adds one row between them, up to the available monitor height.
    constexpr int MinimumWidth = 278;
    constexpr int Margin = 7;
    constexpr int RowHeight = 18;
    constexpr int ViewportTop = 22;
    constexpr int RowInset = 2;
    constexpr int FooterHeight = 22;
    constexpr int MinimumEditorWidth = 70;
    constexpr int Indent = 12;
    constexpr int ButtonGap = 4;
    constexpr int MinimumCloseWidth = 48;
    constexpr int ScrollbarWidth = 12;

    enum class Source { Plugins, Advanced };

    struct Configuration {
        api::Context& context;
        Source source;
        std::vector<api::PluginInfo> plugins;
        std::vector<settings::Field<std::wstring>> fields;
        std::vector<HWND> controls;
        HWND viewport = nullptr;
        HWND content = nullptr;
        HWND scrollbar = nullptr;
        HWND pluginPicker = nullptr;
        int scrollPosition = 0;
        int scrollLimit = 0;
        int rowHeight = 0;
        int wheelDelta = 0;
        int plugin = -1;
    };

    RECT Units(HWND dialog, int x, int y, int w, int h) {
        RECT r { x, y, x + w, y + h };
        MapDialogRect(dialog, &r);

        return r;
    }

    void Place(HWND dialog, HWND control, int x, int y, int w, int h) {
        RECT r = Units(dialog, x, y, w, h);
        MoveWindow(control, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
    }

    void ScrollSettings(Configuration& c, int position) {
        if (c.scrollLimit == 0) {
            return;
        }

        SCROLLINFO info { sizeof(info), SIF_POS };
        info.nPos = std::clamp(position, 0, c.scrollLimit);
        const int next = SetScrollInfo(c.scrollbar, SB_CTL, &info, TRUE);

        if (c.scrollPosition != next) {
            c.scrollPosition = next;
            SetWindowPos(c.content, nullptr, 0, -next, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    bool ScrollWheel(Configuration& c, WPARAM wheel, LPARAM point) {
        RECT viewport {}, scrollbar {};
        GetWindowRect(c.viewport, &viewport);
        GetWindowRect(c.scrollbar, &scrollbar);
        const POINT pointer { GET_X_LPARAM(point), GET_Y_LPARAM(point) };

        if (!c.scrollLimit || (!PtInRect(&viewport, pointer) && !PtInRect(&scrollbar, pointer))) {
            return false;
        }

        c.wheelDelta += GET_WHEEL_DELTA_WPARAM(wheel);
        const int steps = c.wheelDelta / WHEEL_DELTA;
        c.wheelDelta %= WHEEL_DELTA;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        RECT client {};
        GetClientRect(c.viewport, &client);
        const int distance = lines == WHEEL_PAGESCROLL ? client.bottom : c.rowHeight * static_cast<int>(lines);
        ScrollSettings(c, c.scrollPosition - steps * distance);

        return true;
    }

    void ScrollbarCommand(Configuration& c, WPARAM command) {
        SCROLLINFO info { sizeof(info), SIF_PAGE | SIF_TRACKPOS };
        GetScrollInfo(c.scrollbar, SB_CTL, &info);
        int next = c.scrollPosition;

        switch (LOWORD(command)) {
            case SB_LINEUP:
                next -= c.rowHeight;
                break;
            case SB_LINEDOWN:
                next += c.rowHeight;
                break;
            case SB_PAGEUP:
                next -= static_cast<int>(info.nPage);
                break;
            case SB_PAGEDOWN:
                next += static_cast<int>(info.nPage);
                break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
                next = info.nTrackPos;
                break;
            case SB_TOP:
                next = 0;
                break;
            case SB_BOTTOM:
                next = c.scrollLimit;
                break;
        }

        ScrollSettings(c, next);
    }

    LRESULT CALLBACK SettingsInput(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        auto& c = *reinterpret_cast<Configuration*>(data);

        if (message == WM_MOUSEWHEEL && !SendMessageW(window, CB_GETDROPPEDSTATE, 0, 0) && ScrollWheel(c, w, l)) {
            return 0;
        }

        if (message == WM_SETFOCUS && GetParent(window) == c.content) {
            RECT rect {}, client {};
            GetWindowRect(window, &rect);
            MapWindowPoints(nullptr, c.viewport, reinterpret_cast<POINT*>(&rect), 2);
            GetClientRect(c.viewport, &client);

            if (rect.top < 0) {
                ScrollSettings(c, c.scrollPosition + rect.top);
            }
            else if (rect.bottom > client.bottom) {
                ScrollSettings(c, c.scrollPosition + rect.bottom - client.bottom);
            }
        }

        if ((window == c.content || window == c.viewport) &&
            (message == WM_COMMAND || message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT ||
                message == WM_CTLCOLORLISTBOX || message == WM_CTLCOLORBTN))
        {
            return SendMessageW(GetParent(window), message, w, l);
        }

        return DefSubclassProc(window, message, w, l);
    }

    HWND Add(HWND h, Configuration& c, const wchar_t* cls, const std::wstring& text, DWORD style, int id, int x, int y,
        int w, int height, DWORD ex = 0) {
        RECT r = Units(h, x, y, w, height);
        HWND control = CreateWindowExW(ex, cls, text.c_str(), WS_CHILD | WS_VISIBLE | style, r.left, r.top,
            r.right - r.left, r.bottom - r.top, c.content, (HMENU) (INT_PTR) id, GetModuleHandleW(nullptr), nullptr);
        if (!control) {
            throw std::runtime_error("Could not create the settings editor.");
        }

        SendMessageW(control, WM_SETFONT, SendMessageW(h, WM_GETFONT, 0, 0), TRUE);
        c.controls.push_back(control);
        SetWindowSubclass(control, SettingsInput, 1, reinterpret_cast<DWORD_PTR>(&c));

        return control;
    }

    std::wstring Display(const api::SettingField& field) {
        if (auto v = std::get_if<std::string>(&field.value)) {
            return wtl::Wide(*v);
        }

        if (auto v = std::get_if<int32_t>(&field.value)) {
            return std::to_wstring(*v);
        }

        if (auto v = std::get_if<double>(&field.value)) {
            std::wostringstream out;
            out << std::fixed << std::setprecision(std::clamp(field.precision, 0, 15)) << *v;

            return out.str();
        }

        return {};
    }

    void UpdateDependencies(Configuration& c) {
        for (size_t row = 0; row < c.fields.size(); ++row) {
            const auto& key = c.fields[row].enabledBy;
            if (key.empty()) {
                continue;
            }
            const auto parent = std::find_if(c.fields.begin(), c.fields.end(), [&](const auto& field) {
                return field.key == key;
            });
            const bool enabled = parent != c.fields.end() &&
                IsDlgButtonChecked(c.content, Editor + int(parent - c.fields.begin()) * 2) == BST_CHECKED;
            EnableWindow(GetDlgItem(c.content, Editor + int(row) * 2), enabled);
        }
    }

    void Render(HWND h, Configuration& c) {
        for (HWND control : c.controls) {
            DestroyWindow(control);
        }

        c.controls.clear();
        c.scrollPosition = c.wheelDelta = 0;
        const bool advanced = c.source == Source::Advanced;
        const int top = advanced ? Margin : ViewportTop;
        const int fixedUnits = top + RowInset + FooterHeight;
        const int count = static_cast<int>(c.fields.size());
        RECT client {}, outer {}, ownerBounds {};
        GetClientRect(h, &client);
        GetWindowRect(h, &outer);
        const HWND owner = GetWindow(h, GW_OWNER);

        if (owner) {
            GetWindowRect(GetAncestor(owner, GA_ROOTOWNER), &ownerBounds);
        }

        MONITORINFO monitor { sizeof(monitor) };
        GetMonitorInfoW(MonitorFromWindow(owner ? owner : h, MONITOR_DEFAULTTONEAREST), &monitor);
        const int workHeight = monitor.rcWork.bottom - monitor.rcWork.top;
        const int ownerHeight = ownerBounds.bottom - ownerBounds.top;
        const int maxHeight = std::min(workHeight, (ownerHeight > 0 ? ownerHeight : workHeight) * 3 / 4);
        const int chrome = outer.bottom - outer.top - client.bottom;
        c.rowHeight = Units(h, 0, 0, 0, RowHeight).bottom;
        const int fixedHeight = Units(h, 0, 0, 0, fixedUnits).bottom + chrome;
        int visible = std::clamp((maxHeight - fixedHeight) / std::max(1, c.rowHeight), 1, std::max(1, count));

        while (visible > 1 && Units(h, 0, 0, 0, fixedUnits + visible * RowHeight).bottom + chrome > maxHeight) {
            --visible;
        }

        const bool scrolling = count > visible;
        const int editorInset = scrolling ? ScrollbarWidth : 0;
        /* plugin fields are supplied at runtime. convert measured pixels
        back to the template's dialog units, rounding outward at any dpi. */
        const int base = Units(h, 0, 0, 4, 0).right;
        const auto units = [base](int pixels) {
            return (4 * pixels + base - 1) / base;
        };
        const wtl::TextMetrics metrics(h);
        const auto measure = [&](const std::wstring& text) {
            return units(metrics.Width(text));
        };
        const auto setLabel = Localize(L"set");
        const int setWidth = measure(setLabel) + 2 * Margin;
        int labelWidth = 0, checkWidth = 0;
        for (const auto& field : c.fields) {
            const int width = measure(field.label);
            if (std::holds_alternative<bool>(field.value)) {
                checkWidth = std::max(checkWidth, width + (field.enabledBy.empty() ? 0 : Indent) + 2 * Margin);
            }
            else {
                labelWidth = std::max(labelWidth, width);
            }
        }

        const int decoration = outer.right - outer.left - client.right;
        const int limit = units(monitor.rcWork.right - monitor.rcWork.left - decoration) - 2 * Margin;
        const int editorSpace = MinimumEditorWidth + (advanced ? 0 : setWidth + ButtonGap);
        const int required = std::max(checkWidth, labelWidth + ButtonGap + editorSpace);
        const int dialogWidth =
            std::clamp(required + 2 * Margin + editorInset, MinimumWidth, std::max(MinimumWidth, limit));
        const int viewportWidth = dialogWidth - editorInset;
        const int right = viewportWidth - Margin;
        const int setLeft = right - setWidth;
        const int editorLeft = std::min(Margin + labelWidth + ButtonGap, right - editorSpace);

        if (!advanced) {
            auto label = GetDlgItem(h, IDC_PLUGIN_LABEL);
            auto enabled = GetDlgItem(h, IDC_PLUGIN_ENABLED);
            const int pickerLeft = Margin + units(wtl::CaptionWidth(label)) + ButtonGap;
            const int enabledWidth = units(wtl::ButtonWidth(enabled));
            const int enabledLeft = dialogWidth - Margin - enabledWidth;
            Place(h, label, Margin, 9, pickerLeft - Margin - ButtonGap, 11);
            Place(h, c.pluginPicker, pickerLeft, 6, enabledLeft - pickerLeft - ButtonGap, 120);
            Place(h, enabled, enabledLeft, 7, enabledWidth, 13);
        }
        for (int i = 0; i < count; ++i) {
            const auto& f = c.fields[i];
            const int y = RowInset + i * RowHeight;
            const auto& name = f.label;

            if (std::holds_alternative<bool>(f.value)) {
                const int left = Margin + (f.enabledBy.empty() ? 0 : Indent);
                HWND box =
                    Add(h, c, L"BUTTON", name, WS_TABSTOP | BS_AUTOCHECKBOX, Editor + i * 2, left, y, right - left, 14);
                SendMessageW(box, BM_SETCHECK, std::get<bool>(f.value), 0);
                continue;
            }

            Add(h, c, L"STATIC", name, SS_NOPREFIX | SS_ENDELLIPSIS, -1, Margin, y + 3, editorLeft - Margin - ButtonGap,
                11);
            auto value = Display(f);

            if (!f.choices.empty()) {
                HWND combo = Add(h, c, L"COMBOBOX", L"", WS_VSCROLL | WS_TABSTOP | CBS_DROPDOWNLIST, Editor + i * 2,
                    editorLeft, y, right - editorLeft, 120);
                for (auto& choice : f.choices) {
                    SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM) wtl::Wide(choice).c_str());
                }

                wtl::FitComboDropDown(combo);
                SendMessageW(
                    combo, CB_SETCURSEL, SendMessageW(combo, CB_FINDSTRINGEXACT, -1, (LPARAM) value.c_str()), 0);
            }
            else {
                const DWORD style = WS_TABSTOP | ES_AUTOHSCROLL | (f.masked ? ES_PASSWORD : 0);
                const int end = advanced ? right : setLeft - ButtonGap;
                Add(h, c, L"EDIT", value, style, Editor + i * 2, editorLeft, y, end - editorLeft, 14, WS_EX_CLIENTEDGE);
                if (!advanced) {
                    Add(h, c, L"BUTTON", setLabel, WS_TABSTOP, Editor + i * 2 + 1, setLeft, y - 1, setWidth, 16);
                }
            }
        }

        UpdateDependencies(c);
        if (!count) {
            Add(h, c, L"STATIC", Localize(L"no_settings_available"), 0, -1, Margin, RowInset + 3, right - Margin, 11);
        }

        const int visibleHeight = RowInset + visible * RowHeight;
        Place(h, c.viewport, 0, top, viewportWidth, visibleHeight);
        Place(h, c.scrollbar, viewportWidth, top, editorInset, visibleHeight);
        SCROLLINFO info { sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS };
        RECT viewportClient {};
        GetClientRect(c.viewport, &viewportClient);
        info.nPage = viewportClient.bottom;
        const int contentHeight = Units(h, 0, 0, 0, RowInset + std::max(1, count) * RowHeight).bottom;
        SetWindowPos(c.content, nullptr, 0, 0, viewportClient.right, contentHeight, SWP_NOZORDER | SWP_NOACTIVATE);
        c.scrollLimit = std::max(0, contentHeight - static_cast<int>(viewportClient.bottom));
        info.nMax = c.scrollLimit ? contentHeight - 1 : std::max(0L, viewportClient.bottom - 1);
        SetScrollInfo(c.scrollbar, SB_CTL, &info, TRUE);
        const int footer = top + visibleHeight;
        const int closeWidth = std::max(MinimumCloseWidth, units(wtl::ButtonWidth(GetDlgItem(h, IDOK))));
        const int closeLeft = dialogWidth - Margin - closeWidth;
        if (advanced) {
            const int cancelWidth = std::max(MinimumCloseWidth, units(wtl::ButtonWidth(GetDlgItem(h, IDCANCEL))));
            Place(h, GetDlgItem(h, IDCANCEL), closeLeft - ButtonGap - cancelWidth, footer, cancelWidth, 16);
        }
        Place(h, GetDlgItem(h, IDOK), closeLeft, footer, closeWidth, 16);
        RECT desired = Units(h, 0, 0, dialogWidth, footer + FooterHeight);
        SetWindowPos(h, nullptr, 0, 0, desired.right + decoration, desired.bottom + chrome,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        wtl::ApplyCaptionTheme(h);
        ShowWindow(c.scrollbar, c.scrollLimit > 0 ? SW_SHOWNA : SW_HIDE);
    }

    void Load(HWND h, Configuration& c) {
        c.plugin = int(SendDlgItemMessageW(h, IDC_PLUGIN_PICKER, CB_GETCURSEL, 0, 0));
        c.fields.clear();

        if (c.plugin >= 0) {
            auto& p = c.plugins.at(c.plugin);
            CheckDlgButton(h, IDC_PLUGIN_ENABLED, p.enabled);

            if (!p.id.empty()) {
                if (auto schema = api::ReadPluginSettings(c.context, p.id)) {
                    for (auto& field : *schema) {
                        auto label = wtl::Wide(field.key);
                        const bool masked = field.key == "password";
                        c.fields.push_back({ std::move(field), std::move(label), {}, masked });
                    }
                }
            }
        }

        EnableWindow(GetDlgItem(h, IDC_PLUGIN_ENABLED), c.plugin >= 0);
        Render(h, c);
        wtl::CenterDialog(h);
    }

    template<class T> T Number(const std::string& text) {
        T value {};
        auto end = text.data() + text.size();
        auto result = std::from_chars(text.data(), end, value);

        if (result.ec != std::errc {} || result.ptr != end || !std::isfinite(double(value))) {
            throw std::runtime_error("Enter a valid number.");
        }

        return value;
    }

    api::SettingValue ReadValue(const Configuration& c, int row) {
        auto& field = c.fields.at(row);
        int id = Editor + row * 2;
        auto value = field.value;

        if (std::holds_alternative<bool>(value)) {
            value = IsDlgButtonChecked(c.content, id) == BST_CHECKED;
        }
        else {
            HWND editor = GetDlgItem(c.content, id);
            auto text = wtl::Utf8(wtl::DialogText(c.content, id));

            if (!field.choices.empty()) {
                int choice = int(SendMessageW(editor, CB_GETCURSEL, 0, 0));

                if (choice < 0 || size_t(choice) >= field.choices.size()) {
                    return field.value;
                }

                text = field.choices[choice];
            }

            if (std::holds_alternative<int32_t>(value)) {
                const auto number = Number<int32_t>(text);
                if (number < field.minimum || number > field.maximum) {
                    throw std::runtime_error("Number outside the allowed range.");
                }
                value = number;
            }
            else if (std::holds_alternative<double>(value)) {
                value = Number<double>(text);
            }
            else {
                value = text;
            }
        }

        return value;
    }

    bool ApplyAdvanced(HWND h, Configuration& c) {
        std::vector<api::SettingValue> draft;
        for (int row = 0; row < int(c.fields.size()); ++row) {
            try {
                draft.push_back(ReadValue(c, row));
            }
            catch (const std::runtime_error&) {
                const auto& field = c.fields[row];
                const auto message = field.label + L"\n" + Localize(L"advanced_range") + L" (" +
                    std::to_wstring(int32_t(field.minimum)) + L"\u2013" + std::to_wstring(int32_t(field.maximum)) +
                    L").";
                MessageBoxW(h, message.c_str(), Localize(L"advanced_settings").c_str(), MB_ICONWARNING);
                HWND control = GetDlgItem(c.content, Editor + row * 2);
                SetFocus(control);
                SendMessageW(control, EM_SETSEL, 0, -1);
                return false;
            }
        }
        settings::SaveAdvanced(c.fields, draft);
        return true;
    }

    void ApplyPlugin(Configuration& c, int row) {
        auto& field = c.fields.at(row);
        auto value = ReadValue(c, row);
        const auto& plugin = c.plugins.at(c.plugin);
        auto status = api::WritePluginSetting(c.context, plugin.id, field.key, value);

        if (status != MC_OK) {
            throw api::Error(status);
        }

        field.value = value;
        status = api::ApplyPluginSettings(c.context, plugin.id);

        if (status != MC_OK) {
            throw api::Error(status);
        }
    }

    INT_PTR CALLBACK Proc(HWND h, UINT msg, WPARAM w, LPARAM l) {
        auto* c = reinterpret_cast<Configuration*>(GetWindowLongPtrW(h, DWLP_USER));

        try {
            if (msg == WM_INITDIALOG) {
                LocalizeDialog(h);
                wtl::ApplyCaptionTheme(h);
                c = reinterpret_cast<Configuration*>(l);
                c->viewport = GetDlgItem(h, Viewport);
                SetWindowLongPtrW(
                    c->viewport, GWL_EXSTYLE, GetWindowLongPtrW(c->viewport, GWL_EXSTYLE) | WS_EX_COMPOSITED);
                c->content = CreateWindowExW(WS_EX_CONTROLPARENT, L"Static", nullptr,
                    WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN, 0, 0, 0, 0, c->viewport,
                    reinterpret_cast<HMENU>(IDC_PLUGIN_CONTENT), GetModuleHandleW(nullptr), nullptr);
                if (!c->content) {
                    EndDialog(h, IDCANCEL);

                    return TRUE;
                }

                c->scrollbar = GetDlgItem(h, Scrollbar);
                c->pluginPicker = GetDlgItem(h, IDC_PLUGIN_PICKER);

                for (HWND control : { c->viewport, c->content, c->scrollbar, c->pluginPicker }) {
                    SetWindowSubclass(control, SettingsInput, 1, reinterpret_cast<DWORD_PTR>(c));
                }

                SetWindowLongPtrW(h, DWLP_USER, l);
                if (c->source == Source::Advanced) {
                    for (int id : { IDC_PLUGIN_LABEL, IDC_PLUGIN_PICKER, IDC_PLUGIN_ENABLED }) {
                        ShowWindow(GetDlgItem(h, id), SW_HIDE);
                    }
                    SetWindowTextW(h, Localize(L"advanced_settings").c_str());
                    SetDlgItemTextW(h, IDOK, Localize(L"apply").c_str());
                    ShowWindow(GetDlgItem(h, IDCANCEL), SW_SHOW);
                    c->fields = settings::AdvancedFields<std::wstring>([](const wchar_t* key, const char*) {
                        return Localize(key);
                    });
                    Render(h, *c);
                    wtl::CenterDialog(h);
                    return TRUE;
                }
                c->plugins = api::ListPlugins(c->context);

                for (auto& p : c->plugins) {
                    SendDlgItemMessageW(h, IDC_PLUGIN_PICKER, CB_ADDSTRING, 0,
                        (LPARAM) wtl::Wide(p.name.empty() ? p.filename : p.name).c_str());
                }

                wtl::FitComboDropDown(c->pluginPicker);
                SendDlgItemMessageW(h, IDC_PLUGIN_PICKER, CB_SETCURSEL, 0, 0);
                Load(h, *c);

                return TRUE;
            }

            if (c && msg == WM_VSCROLL && reinterpret_cast<HWND>(l) == c->scrollbar) {
                ScrollbarCommand(*c, w);

                return TRUE;
            }

            if (c && msg == WM_MOUSEWHEEL && ScrollWheel(*c, w, l)) {
                return TRUE;
            }

            if (msg != WM_COMMAND || !c) {
                return FALSE;
            }

            int id = LOWORD(w), event = HIWORD(w);

            if (id == IDOK || id == IDCANCEL) {
                if (id == IDCANCEL || c->source == Source::Plugins || ApplyAdvanced(h, *c)) {
                    EndDialog(h, id);
                }
            }
            else if (id == IDC_PLUGIN_PICKER && event == CBN_SELCHANGE) {
                Load(h, *c);
            }
            else if (id == IDC_PLUGIN_ENABLED && c->plugin >= 0) {
                auto& p = c->plugins.at(c->plugin);
                bool enabled = IsDlgButtonChecked(h, id) == BST_CHECKED;
                auto status = api::SetPluginEnabled(c->context, p.filename, enabled);

                if (status == MC_OK) {
                    p.enabled = enabled;
                }

                CheckDlgButton(h, id, p.enabled);

                if (status != MC_OK) {
                    throw api::Error(status);
                }
            }
            else if (id >= Editor && static_cast<size_t>((id - Editor) / 2) < c->fields.size()) {
                const bool setButton = (id - Editor) % 2 != 0;
                const int row = (id - Editor) / 2;

                if (c->source == Source::Advanced) {
                    if (event == BN_CLICKED) {
                        UpdateDependencies(*c);
                    }
                }
                else if ((setButton && event == BN_CLICKED) ||
                    (!setButton && (event == CBN_SELCHANGE || event == BN_CLICKED)))
                {
                    ApplyPlugin(*c, row);
                }
            }
            else {
                return FALSE;
            }
        }
        catch (const std::exception& e) {
            if (c && c->source == Source::Advanced) {
                const auto key = msg == WM_INITDIALOG ? L"advanced_read_failed" : L"advanced_save_failed";
                MessageBoxW(h, Localize(key).c_str(), Localize(L"advanced_settings").c_str(), MB_ICONWARNING);
            }
            else {
                MessageBoxA(h, e.what(), "Plugin settings", MB_ICONERROR);
            }
            if (msg == WM_INITDIALOG) {
                EndDialog(h, IDCANCEL);
            }
        }

        return TRUE;
    }
}

void ConfigurePlugins(api::Context& context, HWND parent) {
    Configuration configuration { context, Source::Plugins };
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PLUGINS), parent, Proc, (LPARAM) &configuration);
}

void AdvancedSettings(api::Context& context, HWND parent) {
    Configuration configuration { context, Source::Advanced };
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_PLUGINS), parent, Proc, (LPARAM) &configuration);
}
