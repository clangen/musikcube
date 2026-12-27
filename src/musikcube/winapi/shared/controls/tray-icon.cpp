#include "tray-icon.h"
#include <commctrl.h>
#include <windowsx.h>

namespace wtl {
    namespace {
        /* registered messages fit in the 16-bit icon ID used by version 4.
        reuse the value to avoid the low IDs hosts often use for other icons. */
        const UINT callback = RegisterWindowMessageW(L"wtl.shared.TrayIcon.Callback");
        const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    }

    bool TrayIcon::Show(HWND owner, HICON icon, const wchar_t* tooltip, WORD command, HMENU popup) {
        DWORD_PTR existing = 0;
        if (this->data.hWnd || !icon || !command || !callback || !taskbarCreated ||
            GetWindowThreadProcessId(owner, nullptr) != GetCurrentThreadId() || GetAncestor(owner, GA_ROOT) != owner ||
            GetWindowSubclass(owner, Input, callback, &existing) ||
            !SetWindowSubclass(owner, Input, callback, reinterpret_cast<DWORD_PTR>(this)))
        {
            return false;
        }

        this->data.cbSize = sizeof(this->data);
        this->data.hWnd = owner;
        this->data.uID = callback;
        this->data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
        this->data.uCallbackMessage = callback;
        this->data.hIcon = icon;
        wcsncpy_s(this->data.szTip, tooltip ? tooltip : L"", _TRUNCATE);
        this->openCommand = command;
        this->menu = popup;
        if (!Install()) {
            Remove();
            return false;
        }
        return true;
    }

    bool TrayIcon::Install() {
        this->installed = Shell_NotifyIconW(NIM_ADD, &this->data) != FALSE;
        if (!this->installed) {
            return false;
        }
        this->data.uVersion = NOTIFYICON_VERSION_4;
        return Shell_NotifyIconW(NIM_SETVERSION, &this->data) != FALSE;
    }

    bool TrayIcon::Notify(const wchar_t* title, const wchar_t* message) const {
        if (!this->installed || !message || !*message) {
            return false;
        }
        /* keep transient text out of the icon data used to recover after
        Explorer restarts. stale playback messages can be discarded. */
        auto notice = this->data;
        notice.uFlags = NIF_INFO | NIF_REALTIME;
        notice.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND | NIIF_RESPECT_QUIET_TIME;
        wcsncpy_s(notice.szInfoTitle, title ? title : L"", _TRUNCATE);
        wcsncpy_s(notice.szInfo, message, _TRUNCATE);
        return Shell_NotifyIconW(NIM_MODIFY, &notice) != FALSE;
    }

    void TrayIcon::Remove() {
        if (this->data.hWnd) {
            RemoveWindowSubclass(this->data.hWnd, Input, callback);
            if (this->installed) {
                Shell_NotifyIconW(NIM_DELETE, &this->data);
                this->installed = false;
            }
            this->data = {};
            this->menu = nullptr;
        }
    }

    void TrayIcon::Popup(POINT point) {
        if (!this->menu) {
            return;
        }
        const HWND owner = this->data.hWnd;
        if (point.x == -1 && point.y == -1) {
            NOTIFYICONIDENTIFIER id { sizeof(id), owner, this->data.uID };
            RECT bounds {};
            if (SUCCEEDED(Shell_NotifyIconGetRect(&id, &bounds))) {
                point = { bounds.left, bounds.top };
            }
            else {
                GetCursorPos(&point);
            }
        }
        SetForegroundWindow(owner);
        const auto command =
            TrackPopupMenu(this->menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, owner, nullptr);
        /* finish the shell's foreground transition even if the user dismissed the menu. */
        PostMessageW(owner, command ? WM_COMMAND : WM_NULL, command, 0);
    }

    LRESULT CALLBACK TrayIcon::Input(HWND owner, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR context) {
        auto& self = *reinterpret_cast<TrayIcon*>(context);
        if (message == WM_NCDESTROY) {
            self.Remove();
        }
        else if (message == taskbarCreated) {
            /* a DPI change can also trigger this broadcast with the icon still present. */
            if (!Shell_NotifyIconW(NIM_MODIFY, &self.data) && !self.Install()) {
                const WORD command = self.openCommand;
                self.Remove();
                PostMessageW(owner, WM_COMMAND, command, 0);
            }
        }
        else if (message == callback && HIWORD(l) == self.data.uID) {
            switch (LOWORD(l)) {
                case NIN_SELECT:
                case NIN_KEYSELECT:
                case NIN_BALLOONUSERCLICK:
                    PostMessageW(owner, WM_COMMAND, self.openCommand, 0);
                    break;
                case WM_CONTEXTMENU:
                    self.Popup({ GET_X_LPARAM(w), GET_Y_LPARAM(w) });
                    break;
            }
            return 0;
        }
        return DefSubclassProc(owner, message, w, l);
    }
}
