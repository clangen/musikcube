#pragma once
#include <windows.h>
#include <shellapi.h>

namespace wtl {
    /* one notification icon per top-level owner. create, use and destroy it
    on the owner's UI thread. the owner receives ordinary WM_COMMANDs. */
    class TrayIcon {
    public:
        TrayIcon() = default;
        TrayIcon(const TrayIcon&) = delete;

        ~TrayIcon() { Remove(); }

        TrayIcon& operator=(const TrayIcon&) = delete;

        /* borrow the icon and optional popup menu until `Remove()` or owner teardown.
        only hide the owner if this succeeds. activation (including keyboard
        activation) and failed recovery after Explorer restarts send openCommand. */
        bool Show(HWND owner, HICON icon, const wchar_t* tooltip, WORD openCommand, HMENU menu = nullptr);
        bool Installed() const { return this->installed; }
        bool Notify(const wchar_t* title, const wchar_t* message) const;
        void Remove();

    private:
        static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        bool Install();
        void Popup(POINT point);

        NOTIFYICONDATAW data {};
        bool installed = false;
        WORD openCommand = 0;
        HMENU menu = nullptr;
    };
}
