#include "app/settings/theme-settings.h"
#include <windows.h>
#include <atlbase.h>
#include <atlapp.h>
#include "entry-points.h"
#include "app/player-instance.h"
#include "shared/theme/theme.h"
#include "app/settings/localization.h"
#include <shellapi.h>
#include <gdiplus.h>
#include <string_view>

CAppModule _Module;

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!args) {
        return 1;
    }
    const bool independent = count > 1 && std::wstring_view(args[1]) == L"--allow-multiple-instances";
    const int first = independent ? 2 : 1;
    const std::wstring mode = count > first ? args[first] : L"";
    const bool indexer = mode == L"--indexer";
    const bool remote = mode == L"--remote";
    const std::wstring host = remote && count > first + 1 ? args[first + 1] : L"";
    LocalFree(args);

    if (remote && host.empty()) {
        MessageBoxW(nullptr, L"Specify a remote hostname.", L"musikcube", MB_ICONERROR);
        return 1;
    }

    /* redirect before opening settings or initializing a second playback
    session. the standalone URI dialog has no library or main frame. */
    const bool library = mode.empty() || mode == L"--library" || indexer || remote;
    PlayerInstance player;
    if (library && !independent) {
        const auto result = player.Start(indexer, host);
        if (result != PlayerInstance::Result::Start) {
            return result == PlayerInstance::Result::Redirected ? 0 : 1;
        }
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput graphicsInput;
    ULONG_PTR graphicsToken = 0;

    if (Gdiplus::GdiplusStartup(&graphicsToken, &graphicsInput, nullptr) != Gdiplus::Ok) {
        MessageBoxW(nullptr, L"Could not initialize graphics.", L"musikcube", MB_OK | MB_ICONERROR);
        CoUninitialize();
        return 1;
    }

    INITCOMMONCONTROLSEX controls { sizeof(controls),
        ICC_STANDARD_CLASSES | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES | ICC_TREEVIEW_CLASSES | ICC_DATE_CLASSES };
    InitCommonControlsEx(&controls);
    _Module.Init(nullptr, instance);
    InitializeTheme();
    InitializeLocalization();
    const int result = library ? RunMainWindow(player, show, indexer, host) : RunUri(mode);

    _Module.Term();
    Gdiplus::GdiplusShutdown(graphicsToken);
    CoUninitialize();

    return result;
}
