#pragma once
#include <windows.h>
#include <shellapi.h>

namespace wtl {
    /* one notification icon per top-level owner. create, use and destroy it
    on the owner's UI thread. the owner receives ordinary WM_COMMANDs. */
    class TrayIcon {
    public:
        using Notify = decltype(&Shell_NotifyIconW);

        explicit TrayIcon(Notify notify = Shell_NotifyIconW)
        : notify(notify) {}
        TrayIcon(const TrayIcon&) = delete;

        ~TrayIcon() { Remove(); }

        TrayIcon& operator=(const TrayIcon&) = delete;

        /* the owner keeps the icon and menu alive until removal. on shell
        recovery failure, fall back to activation unless a separate restore
        command was supplied. */
        struct Commands {
            WORD activate;
            WORD restore = 0;
            WORD dismiss = 0;
            WORD refresh = 0;
        };
        bool Show(HWND owner, HICON icon, const wchar_t* tooltip, Commands commands, HMENU menu = nullptr);
        bool Installed() const { return this->installed; }
        bool SetIcon(HICON icon);
        RECT Bounds() const;
        void Remove();

    private:
        static LRESULT CALLBACK Input(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR);
        bool Install();
        void Popup(POINT point);

        Notify notify;
        NOTIFYICONDATAW data {};
        bool installed = false;
        Commands commands {};
        POINT activation { -1, -1 };
        HMENU menu = nullptr;
    };
}
