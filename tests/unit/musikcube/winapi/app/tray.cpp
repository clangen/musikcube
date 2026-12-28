#include "app/tray.h"
#include "resources/resources.h"
#include <filesystem>
#include <musikcore/settings.hpp>
#include <gdiplus.h>
#undef NDEBUG
#include <cassert>

CAppModule _Module;

namespace {
    bool installed = false;
    bool accepting = true;
    int additions = 0;

    /* simulate an Explorer restart without touching the user's taskbar.
    version negotiation, subclassing and command delivery still run normally. */
    BOOL WINAPI Notify(DWORD message, NOTIFYICONDATAW* icon) {
        assert(!(icon->uFlags & NIF_INFO));
        assert(icon->hIcon && wcscmp(icon->szTip, L"musikcube") == 0);

        switch (message) {
            case NIM_ADD:
                assert(!installed);
                ++additions;
                installed = accepting;
                return installed;
            case NIM_SETVERSION:
                return installed && icon->uVersion == NOTIFYICON_VERSION_4;
            case NIM_MODIFY:
                return installed;
            case NIM_DELETE:
                assert(installed);
                installed = false;
                return TRUE;
        }
        return FALSE;
    }

    void ExpectCommand(HWND window, WORD command, WORD event = 0) {
        MSG msg {};
        assert(PeekMessageW(&msg, window, WM_COMMAND, WM_COMMAND, PM_REMOVE));
        assert(msg.wParam == MAKEWPARAM(command, event));
    }

    void CheckSettings() {
        musik::core::api::Settings settings(MC_SETTINGS_APPLICATION);
        settings.SetBool("WtlNotifyPlaybackState", true);
        settings.SetBool("WtlNotifyTrackChange", true);
        assert(settings.Save() == MC_OK);

        HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP | WS_VISIBLE, -32000, -32000, 20, 20, nullptr, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(window);
        wtl::TrayIcon invalid(Notify);
        assert(!invalid.Show(window, nullptr, L"musikcube", { IDM_TRAY_TOGGLE }));

        PlayerTray tray(Notify);
        tray.Initialize(window);
        tray.Hide();
        assert(!tray.CloseToTray() && additions == 0 && IsWindowVisible(window));

        accepting = false;
        assert(!tray.SetEnabled(true));
        tray.Hide();
        assert(!tray.CloseToTray() && IsWindowVisible(window));

        accepting = true;
        assert(tray.SetEnabled(true) && installed);
        assert(tray.SetEnabled(true) && additions == 2);
        tray.Remove();
        assert(!installed);

        PlayerTray loaded(Notify);
        loaded.Initialize(window);
        assert(loaded.CloseToTray() && installed && additions == 3);

        const auto callback = RegisterWindowMessageW(L"wtl.shared.TrayIcon.Callback");
        SendMessageW(window, callback, 0, MAKELPARAM(NIN_KEYSELECT, callback));
        ExpectCommand(window, IDM_TRAY_TOGGLE, NIN_KEYSELECT);

        /* the action must already be queued when Explorer returns from
        the click callback, without pumping a timer first. */
        SendMessageW(window, callback, 0, MAKELPARAM(NIN_SELECT, callback));
        ExpectCommand(window, IDM_TRAY_TOGGLE, NIN_SELECT);
        SendMessageW(window, callback, 0, MAKELPARAM(WM_LBUTTONDBLCLK, callback));
        MSG pending {};
        assert(!PeekMessageW(&pending, window, WM_COMMAND, WM_COMMAND, PM_REMOVE));

        const auto restart = RegisterWindowMessageW(L"TaskbarCreated");
        SendMessageW(window, restart, 0, 0);
        ExpectCommand(window, IDM_TRAY_REFRESH);
        assert(additions == 3);

        installed = false;
        SendMessageW(window, restart, 0, 0);
        ExpectCommand(window, IDM_TRAY_REFRESH);
        assert(installed && additions == 4);

        installed = false;
        accepting = false;
        SendMessageW(window, restart, 0, 0);
        ExpectCommand(window, IDM_TRAY_RESTORE);
        assert(!loaded.CloseToTray());

        accepting = true;
        assert(loaded.SetEnabled(true));
        assert(loaded.SetEnabled(false) && !installed);
        assert(!settings.GetBool("WtlCloseToTray"));

        assert(loaded.SetEnabled(true));
        DestroyWindow(window);
        assert(!installed);
    }
}

int wmain() {
    ULONG_PTR token = 0;
    Gdiplus::GdiplusStartupInput input;
    assert(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok);
    GUID id {};
    wchar_t suffix[40] {};
    assert(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, suffix, _countof(suffix)));
    const auto directory = std::filesystem::temp_directory_path() / (std::wstring(L"musikcube-tray-") + suffix);
    assert(std::filesystem::create_directory(directory));
    assert(SetEnvironmentVariableW(L"APPDATA", directory.c_str()));
    CheckSettings();
    Gdiplus::GdiplusShutdown(token);
    std::filesystem::remove_all(directory);
}
