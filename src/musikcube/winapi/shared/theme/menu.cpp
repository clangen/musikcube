#include "menu.h"
#include "theme.h"
#include <commctrl.h>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>
#include <cwctype>

namespace wtl { namespace Theme {
    namespace {
        struct MenuEntry {
            HMENU menu;
            UINT position;
            UINT type;
            ULONG_PTR previousData;
            UINT dpi;
            std::wstring label;
            std::wstring shortcut;
            int shortcutWidth = 0;
            bool separator;
            bool submenu;
            RECT bounds {};
            UINT state = 0;
        };

        thread_local std::vector<std::unique_ptr<MenuEntry>>* activeEntries = nullptr;

        MenuEntry* FindEntry(ULONG_PTR data) {
            if (!activeEntries || !data) {
                return nullptr;
            }

            for (const auto& entry : *activeEntries) {
                if (reinterpret_cast<ULONG_PTR>(entry.get()) == data) {
                    return entry.get();
                }
            }

            return nullptr;
        }

        struct MenuSession {
            std::vector<std::unique_ptr<MenuEntry>> entries;
            std::vector<std::unique_ptr<MenuEntry>>* previous = activeEntries;

            MenuSession() { activeEntries = &this->entries; }
            ~MenuSession() {
                for (const auto& entry : this->entries) {
                    MENUITEMINFOW info { sizeof(info) };
                    info.fMask = MIIM_FTYPE | MIIM_DATA;
                    info.fType = entry->type;
                    info.dwItemData = entry->previousData;
                    SetMenuItemInfoW(entry->menu, entry->position, TRUE, &info);
                }

                activeEntries = this->previous;
            }
        };

        void PrepareMenu(HMENU menu, UINT dpi, std::vector<std::unique_ptr<MenuEntry>>& entries) {
            const int count = GetMenuItemCount(menu);

            for (int i = 0; i < count; ++i) {
                MENUITEMINFOW info { sizeof(info) };
                info.fMask = MIIM_FTYPE | MIIM_DATA | MIIM_SUBMENU | MIIM_STRING;

                if (!GetMenuItemInfoW(menu, i, TRUE, &info)) {
                    continue;
                }

                std::wstring text(info.cch + 1, L'\0');
                info.dwTypeData = text.data();
                info.cch = static_cast<UINT>(text.size());

                if (!GetMenuItemInfoW(menu, i, TRUE, &info)) {
                    continue;
                }

                text.resize(wcslen(text.c_str()));

                if (info.hSubMenu) {
                    PrepareMenu(info.hSubMenu, dpi, entries);
                }

                auto entry = std::make_unique<MenuEntry>();
                entry->menu = menu;
                entry->position = static_cast<UINT>(i);
                entry->type = info.fType;
                entry->previousData = info.dwItemData;
                entry->dpi = dpi;
                entry->label = std::move(text);
                // Win32 menu strings use a tab to separate the shortcut from the command.
                const auto tab = entry->label.find(L'\t');
                if (tab != std::wstring::npos) {
                    entry->shortcut = entry->label.substr(tab + 1);
                    entry->label.resize(tab);
                }
                entry->separator = (info.fType & MFT_SEPARATOR) != 0;
                entry->submenu = info.hSubMenu != nullptr;
                MENUITEMINFOW update { sizeof(update) };
                update.fMask = MIIM_FTYPE | MIIM_DATA;
                update.fType = info.fType | MFT_OWNERDRAW;
                update.dwItemData = reinterpret_cast<ULONG_PTR>(entry.get());
                entries.push_back(std::move(entry));

                if (!SetMenuItemInfoW(menu, i, TRUE, &update)) {
                    entries.pop_back();
                }
            }
        }

        thread_local unsigned menuPaintRevision = 0;

        POINT PaintPopupFrame(HWND window, HDC dc) {
            RECT bounds {}, client {};
            GetWindowRect(window, &bounds);
            GetClientRect(window, &client);
            MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
            OffsetRect(&client, -bounds.left, -bounds.top);
            const auto& palette = Current();
            auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            const int saved = SaveDC(dc);
            ExcludeClipRect(dc, client.left, client.top, client.right, client.bottom);
            RECT frame { 0, 0, bounds.right - bounds.left, bounds.bottom - bounds.top };
            SetDCBrushColor(dc, palette.panel);
            FillRect(dc, &frame, brush);
            SetDCBrushColor(dc, palette.border);
            FrameRect(dc, &frame, brush);
            RestoreDC(dc, saved);
            return { client.left, client.top };
        }

        // USER32 paints its own arrows after WM_DRAWITEM. Use the row bounds
        // from that draw, even before the popup has its final screen position.
        void PaintSubmenuArrows(HWND window, HDC dc, POINT origin) {
            constexpr UINT GetPopupMenu = 0x01E1;
            HMENU menu = reinterpret_cast<HMENU>(SendMessageW(window, GetPopupMenu, 0, 0));
            const auto& palette = Current();
            auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            const int dpi = GetDpiForWindow(window);
            const int saved = SaveDC(dc);

            for (const auto& entry : *activeEntries) {
                if (entry->menu != menu || !entry->submenu || IsRectEmpty(&entry->bounds)) {
                    continue;
                }

                RECT item = entry->bounds;
                OffsetRect(&item, origin.x, origin.y);
                const bool disabled = (entry->state & (ODS_DISABLED | ODS_GRAYED)) != 0;
                RECT gutter = item;
                gutter.left = item.right - MulDiv(24, dpi, USER_DEFAULT_SCREEN_DPI);
                SetDCBrushColor(dc, (entry->state & ODS_SELECTED) && !disabled ? palette.hover : palette.panel);
                FillRect(dc, &gutter, brush);
                const int x = item.right - MulDiv(10, dpi, USER_DEFAULT_SCREEN_DPI);
                const int y = (item.top + item.bottom) / 2;
                const int size = std::max(2, MulDiv(3, dpi, USER_DEFAULT_SCREEN_DPI));
                HPEN pen = CreatePen(PS_SOLID, std::max(1, MulDiv(1, dpi, USER_DEFAULT_SCREEN_DPI)),
                    disabled ? palette.mutedForeground : palette.foreground);
                const auto previous = SelectObject(dc, pen);
                POINT arrow[] { { x - size, y - size }, { x, y }, { x - size - 1, y + size + 1 } };
                Polyline(dc, arrow, static_cast<int>(std::size(arrow)));
                SelectObject(dc, previous);
                DeleteObject(pen);
            }
            RestoreDC(dc, saved);
        }

        LRESULT CALLBACK PopupInput(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
            if (message == WM_NCDESTROY) {
                RemoveWindowSubclass(window, PopupInput, 1);
                return DefSubclassProc(window, message, w, l);
            }
            if (!activeEntries) {
                return DefSubclassProc(window, message, w, l);
            }

            const auto revision = menuPaintRevision;
            const auto result = DefSubclassProc(window, message, w, l);

            // Windows can build the opening frame in a client-only bitmap.
            // Correct that bitmap directly, before it reaches the screen.
            if (message == WM_PRINTCLIENT || (message == WM_PAINT && w)) {
                PaintSubmenuArrows(window, reinterpret_cast<HDC>(w), {});
            }
            else if (message == WM_PRINT) {
                auto dc = reinterpret_cast<HDC>(w);
                const POINT origin = (l & PRF_NONCLIENT) ? PaintPopupFrame(window, dc) : POINT {};
                if (l & PRF_CLIENT) {
                    PaintSubmenuArrows(window, dc, origin);
                }
            }
            else if (message == WM_NCPAINT || message == WM_PAINT || revision != menuPaintRevision) {
                if (HDC dc = GetWindowDC(window)) {
                    const POINT origin = PaintPopupFrame(window, dc);
                    PaintSubmenuArrows(window, dc, origin);
                    ReleaseDC(window, dc);
                }
            }

            return result;
        }

        LRESULT CALLBACK PopupHook(int code, WPARAM w, LPARAM l) {
            if (code == HC_ACTION && activeEntries) {
                const auto& call = *reinterpret_cast<const CWPSTRUCT*>(l);

                if (call.message == WM_NCPAINT || call.message == WM_WINDOWPOSCHANGING) {
                    wchar_t name[16] {};
                    GetClassNameW(call.hwnd, name, static_cast<int>(std::size(name)));

                    if (wcscmp(name, L"#32768") == 0) {
                        SetWindowSubclass(call.hwnd, PopupInput, 1, 0);
                    }
                }
            }

            return CallNextHookEx(nullptr, code, w, l);
        }

        HFONT MenuFont() {
            NONCLIENTMETRICSW metrics { sizeof(metrics) };

            if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
                return CreateFontIndirectW(&metrics.lfMenuFont);
            }

            return nullptr;
        }
    }

    int TrackMenu(HMENU menu, UINT flags, int x, int y, HWND owner) {
        if (!IsDark()) {
            return TrackPopupMenu(menu, flags, x, y, 0, owner, nullptr);
        }

        MenuSession session;
        PrepareMenu(menu, GetDpiForWindow(owner), session.entries);
        const auto hook = SetWindowsHookExW(WH_CALLWNDPROC, PopupHook, nullptr, GetCurrentThreadId());
        const int command = TrackPopupMenu(menu, flags, x, y, 0, owner, nullptr);

        if (hook) {
            UnhookWindowsHookEx(hook);
        }

        return command;
    }

    bool MeasureMenu(MEASUREITEMSTRUCT& item) {
        if (item.CtlType != ODT_MENU || !item.itemData) {
            return false;
        }

        auto* found = FindEntry(item.itemData);

        if (!found) {
            return false;
        }

        auto& entry = *found;
        const int dpi = entry.dpi ? entry.dpi : 96;

        if (entry.separator) {
            item.itemWidth = 0;
            item.itemHeight = MulDiv(9, dpi, USER_DEFAULT_SCREEN_DPI);

            return true;
        }

        HDC dc = GetDC(nullptr);
        HFONT font = MenuFont();
        HGDIOBJ previous = font ? SelectObject(dc, font) : nullptr;
        SIZE size {};
        GetTextExtentPoint32W(dc, entry.label.c_str(), static_cast<int>(entry.label.size()), &size);
        if (!entry.shortcut.empty()) {
            SIZE shortcut {};
            GetTextExtentPoint32W(dc, entry.shortcut.c_str(), static_cast<int>(entry.shortcut.size()), &shortcut);
            entry.shortcutWidth = shortcut.cx + MulDiv(20, dpi, USER_DEFAULT_SCREEN_DPI);
            size.cx += entry.shortcutWidth;
            size.cy = std::max(size.cy, shortcut.cy);
        }

        if (previous) {
            SelectObject(dc, previous);
        }

        if (font) {
            DeleteObject(font);
        }

        ReleaseDC(nullptr, dc);
        item.itemWidth = size.cx + MulDiv(62, dpi, USER_DEFAULT_SCREEN_DPI);
        item.itemHeight = std::max<int>(size.cy + MulDiv(8, dpi, 96), MulDiv(24, dpi, USER_DEFAULT_SCREEN_DPI));

        return true;
    }

    bool DrawMenu(const DRAWITEMSTRUCT& item) {
        if (item.CtlType != ODT_MENU || !item.itemData) {
            return false;
        }

        auto* found = FindEntry(item.itemData);

        if (!found) {
            return false;
        }

        auto& entry = *found;
        entry.bounds = item.rcItem;
        entry.state = item.itemState;
        ++menuPaintRevision;
        const auto& palette = Current();
        const int dpi = entry.dpi ? entry.dpi : 96;
        const bool disabled = (item.itemState & (ODS_DISABLED | ODS_GRAYED)) != 0;
        const bool selected = (item.itemState & ODS_SELECTED) != 0;
        const int saved = SaveDC(item.hDC);
        HBRUSH brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(item.hDC, selected && !disabled ? palette.hover : palette.panel);
        FillRect(item.hDC, &item.rcItem, brush);

        if (entry.separator) {
            RECT line = item.rcItem;
            line.left += MulDiv(8, dpi, USER_DEFAULT_SCREEN_DPI);
            line.right -= MulDiv(8, dpi, USER_DEFAULT_SCREEN_DPI);
            line.top = (line.top + line.bottom) / 2;
            line.bottom = line.top + 1;
            SetDCBrushColor(item.hDC, palette.border);
            FillRect(item.hDC, &line, brush);
            RestoreDC(item.hDC, saved);

            return true;
        }

        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, disabled ? palette.mutedForeground : palette.foreground);
        HFONT font = MenuFont();

        if (font) {
            SelectObject(item.hDC, font);
        }

        RECT text = item.rcItem;
        text.left += MulDiv(30, dpi, USER_DEFAULT_SCREEN_DPI);
        text.right -= MulDiv(24, dpi, USER_DEFAULT_SCREEN_DPI);
        if (!entry.shortcut.empty()) {
            RECT shortcut = text;
            shortcut.left = text.right - entry.shortcutWidth;
            DrawTextW(
                item.hDC, entry.shortcut.c_str(), -1, &shortcut, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
            text.right = shortcut.left;
        }
        DrawTextW(item.hDC, entry.label.c_str(), -1, &text,
            DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | ((item.itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0));
        if (item.itemState & ODS_CHECKED) {
            RECT mark = item.rcItem;
            mark.right = mark.left + MulDiv(26, dpi, USER_DEFAULT_SCREEN_DPI);
            DrawTextW(item.hDC, L"\u2713", -1, &mark, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        }

        RestoreDC(item.hDC, saved);

        if (font) {
            DeleteObject(font);
        }

        return true;
    }

    bool MenuChar(HMENU menu, wchar_t character, LRESULT& result) {
        if (!activeEntries) {
            return false;
        }

        const auto key = towlower(character);
        int first = -1;
        int next = -1;
        int selected = -1;
        int matches = 0;

        for (int i = 0; i < GetMenuItemCount(menu); ++i) {
            MENUITEMINFOW info { sizeof(info) };
            info.fMask = MIIM_DATA | MIIM_STATE;

            if (!GetMenuItemInfoW(menu, i, TRUE, &info)) {
                continue;
            }

            const auto* entry = FindEntry(info.dwItemData);

            if (!entry || entry->separator || entry->label.empty() || (info.fState & MFS_DISABLED)) {
                continue;
            }

            wchar_t accelerator = entry->label.front();
            auto ampersand = entry->label.find(L'&');

            if (ampersand != std::wstring::npos && ampersand + 1 < entry->label.size() &&
                entry->label[ampersand + 1] != L'&')
            {
                accelerator = entry->label[ampersand + 1];
            }

            if (info.fState & MFS_HILITE) {
                selected = i;
            }

            if (towlower(accelerator) == key) {
                if (first < 0) {
                    first = i;
                }

                if (selected >= 0 && i > selected && next < 0) {
                    next = i;
                }

                ++matches;
            }
        }

        if (!matches) {
            return false;
        }

        result = MAKELRESULT(next >= 0 ? next : first, matches == 1 ? MNC_EXECUTE : MNC_SELECT);

        return true;
    }
}}
