#include "activity-log.h"
#include "list-position.h"
#include "theme/theme.h"
#include "layout/window-placement.h"
#include <algorithm>
#include <vector>
#include <windowsx.h>

namespace wtl {
    void ActivityLog::ApplyTheme() {
        if (!this->m_hWnd) {
            return;
        }

        Theme::ApplyCaption(this->m_hWnd);
        Theme::ApplyNativeControl(this->view);
        ListView::ApplyTheme(this->view);
        RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void ActivityLog::Append(const std::wstring& message) {
        SYSTEMTIME now {};
        GetLocalTime(&now);
        wchar_t time[16] {};
        swprintf_s(time, L"[%02u:%02u:%02u]", now.wHour, now.wMinute, now.wSecond);
        this->entries.push_back({ time, message.substr(0, 4096) });
        this->characters += this->entries.back().Size();

        /* evict in batches to avoid renumbering the entire log on each append. */
        int removed = 0;
        constexpr size_t capacity = 65536;
        if (this->characters > capacity) {
            while (this->characters > capacity - 8192) {
                this->characters -= this->entries.front().Size();
                this->entries.pop_front();
                ++removed;
            }
        }

        if (!this->m_hWnd || !IsWindowVisible()) {
            return;
        }

        const auto position = ListPosition::Capture(this->view);
        const bool follow = position.top + this->view.GetCountPerPage() >= this->view.GetItemCount();
        if (removed) {
            /* the control stores selection by index. keep it attached to the same messages. */
            std::vector<int> selection;
            for (int row = removed - 1; (row = this->view.GetNextItem(row, LVNI_SELECTED)) >= 0;) {
                selection.push_back(row - removed);
            }
            const int focus = this->view.GetNextItem(-1, LVNI_FOCUSED) - removed;
            const int anchor = this->view.GetSelectionMark() - removed;
            this->view.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            Refresh(this->view);
            for (int row : selection) {
                this->view.SetItemState(row, LVIS_SELECTED, LVIS_SELECTED);
            }
            if (focus >= 0) {
                this->view.SetItemState(focus, LVIS_FOCUSED, LVIS_FOCUSED);
            }
            this->view.SetSelectionMark(std::max(-1, anchor));
            if (!follow) {
                ListPosition { position.top - removed, position.left }.Restore(this->view);
            }
        }
        else {
            Refresh(this->view, RefreshMode::Append);
        }
        if (follow) {
            this->view.EnsureVisible(Count() - 1, FALSE);
        }
    }

    void ActivityLog::Open(HWND owner, const wchar_t* title, Actions labels) {
        this->actions = std::move(labels);
        if (!this->m_hWnd) {
            RECT bounds {};
            ::GetWindowRect(owner, &bounds);
            bounds.right = bounds.left + 1;
            bounds.bottom = bounds.top + 1;
            if (!Create(owner, bounds, title, WS_OVERLAPPEDWINDOW, WS_EX_TOOLWINDOW)) {
                return;
            }

            SizeInitialWindow(this->m_hWnd, { 600, 280 });
            CenterWindowInWorkArea(this->m_hWnd, owner);
        }

        const bool opening = !IsWindowVisible();
        if (opening) {
            this->view.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            Refresh(this->view, RefreshMode::Reset);
        }
        ApplyTheme();
        ShowWindow(SW_SHOWNORMAL);
        if (opening && !this->entries.empty()) {
            this->view.EnsureVisible(this->view.GetItemCount() - 1, FALSE);
        }
        SetForegroundWindow(this->m_hWnd);
        this->view.SetFocus();
    }

    LRESULT ActivityLog::OnCreate(UINT, WPARAM, LPARAM, BOOL&) {
        if (!this->view.Create(this->m_hWnd, rcDefault, nullptr,
                WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_OWNERDATA | LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS, 0, ListId))
        {
            return -1;
        }
        this->view.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP);
        this->view.InsertColumn(0, L"", LVCFMT_LEFT, 0);
        this->view.InsertColumn(1, L"", LVCFMT_LEFT, 0);
        this->list.Attach(this->view);
        UpdateFont();
        return 0;
    }

    void ActivityLog::UpdateFont() {
        NONCLIENTMETRICSW metrics { sizeof(metrics) };
        if (SystemParametersInfoForDpi(
                SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, GetDpiForWindow(this->m_hWnd)))
        {
            if (auto next = CreateFontIndirectW(&metrics.lfMessageFont)) {
                this->view.SetFont(next);
                if (this->font) {
                    this->font.DeleteObject();
                }
                this->font.Attach(next);
                const int padding = MulDiv(24, GetDpiForWindow(this->m_hWnd), 96);
                this->view.SetColumnWidth(0, this->view.GetStringWidth(L"[88:88:88]") + padding);
            }
        }
        this->list.FillColumn(1);
    }

    LRESULT ActivityLog::OnDpi(UINT, WPARAM, LPARAM l, BOOL&) {
        UpdateFont();
        ApplyDpiBounds(this->m_hWnd, l);
        return 0;
    }

    LRESULT ActivityLog::OnSize(UINT, WPARAM, LPARAM size, BOOL&) {
        this->view.MoveWindow(0, 0, LOWORD(size), HIWORD(size));
        return 0;
    }

    LRESULT ActivityLog::OnClose(UINT, WPARAM, LPARAM, BOOL&) {
        ShowWindow(SW_HIDE);
        return 0;
    }

    LRESULT ActivityLog::OnFocus(UINT, WPARAM, LPARAM, BOOL&) {
        this->view.SetFocus();
        return 0;
    }

    int ActivityLog::Count() const {
        return static_cast<int>(this->entries.size());
    }

    std::wstring ActivityLog::Text(int row, int column) const {
        const auto& entry = this->entries[row];
        if (column == 0) {
            return entry.time;
        }

        /* display one line per row. copying still uses the original message. */
        auto message = entry.message;
        for (auto& ch : message) {
            if (ch == L'\r' || ch == L'\n') {
                ch = L' ';
            }
        }
        return message;
    }

    LRESULT ActivityLog::OnDisplayInfo(int, LPNMHDR header, BOOL& handled) {
        return Notify(*header, handled);
    }

    void ActivityLog::CopySelection() {
        std::wstring text;
        for (int row = -1; (row = this->view.GetNextItem(row, LVNI_SELECTED)) >= 0;) {
            const auto& entry = this->entries[row];
            text += entry.time + L" " + entry.message + L"\r\n";
        }
        if (text.empty()) {
            return;
        }
        const auto bytes = (text.size() + 1) * sizeof(wchar_t);
        auto data = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (!data) {
            return;
        }
        if (auto buffer = GlobalLock(data)) {
            memcpy(buffer, text.c_str(), bytes);
            GlobalUnlock(data);
            if (::OpenClipboard(this->m_hWnd)) {
                if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data)) {
                    data = nullptr;
                }
                CloseClipboard();
            }
        }
        if (data) {
            GlobalFree(data);
        }
    }

    LRESULT ActivityLog::OnKeyDown(int, LPNMHDR header, BOOL&) {
        const auto key = reinterpret_cast<NMLVKEYDOWN*>(header)->wVKey;
        if (GetKeyState(VK_CONTROL) < 0) {
            if (key == 'A') {
                this->view.SetItemState(-1, LVIS_SELECTED, LVIS_SELECTED);
            }
            else if (key == 'C' || key == VK_INSERT) {
                CopySelection();
            }
        }
        return 0;
    }

    LRESULT ActivityLog::OnContextMenu(UINT, WPARAM, LPARAM coordinates, BOOL&) {
        POINT point { GET_X_LPARAM(coordinates), GET_Y_LPARAM(coordinates) };
        if (point.x == -1 && point.y == -1) {
            RECT row {};
            this->view.GetItemRect(this->view.GetNextItem(-1, LVNI_FOCUSED), &row, LVIR_BOUNDS);
            point = { row.left, row.bottom };
            this->view.ClientToScreen(&point);
        }
        HMENU menu = CreatePopupMenu();
        AppendMenuW(
            menu, this->view.GetSelectedCount() ? MF_STRING : MF_GRAYED, 1, (this->actions.copy + L"\tCtrl+C").c_str());
        AppendMenuW(
            menu, this->entries.empty() ? MF_GRAYED : MF_STRING, 2, (this->actions.selectAll + L"\tCtrl+A").c_str());
        const auto command =
            TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, this->m_hWnd, nullptr);
        DestroyMenu(menu);
        if (command == 1) {
            CopySelection();
        }
        else if (command == 2) {
            this->view.SetItemState(-1, LVIS_SELECTED, LVIS_SELECTED);
        }
        return 0;
    }
}
