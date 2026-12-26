#include "app/settings/theme-settings.h"
#include <windows.h>
#include <atlbase.h>
#include <atlapp.h>
#include "entry-points.h"
#include "shared/theme/theme.h"
#include "app/settings/localization.h"
#include <shellapi.h>
#include <gdiplus.h>

CAppModule _Module;

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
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
    int count = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &count);
    std::wstring mode = count > 1 ? args[1] : L"";
    std::wstring host = count > 2 ? args[2] : L"";
    LocalFree(args);
    int result = 0;

    if (mode == L"--remote" && host.empty()) {
        MessageBoxW(nullptr, L"Specify a remote hostname.", L"musikcube", MB_ICONERROR);
        result = 1;
    }
    else if (mode.empty() || mode == L"--library" || mode == L"--indexer" || mode == L"--remote") {
        result = RunMainWindow(show, mode == L"--indexer", mode == L"--remote" ? host : L"");
    }
    else {
        result = RunUri(mode);
    }

    _Module.Term();
    Gdiplus::GdiplusShutdown(graphicsToken);
    CoUninitialize();

    return result;
}
