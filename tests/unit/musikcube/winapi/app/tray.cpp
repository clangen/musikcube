#include "app/tray.h"
#include "resources/resources.h"
#include <filesystem>
#undef NDEBUG
#include <cassert>

CAppModule _Module;

namespace {
    void CheckNotifications() {
        const PlaybackNotice stopped;
        const PlaybackNotice prepared { MC_PLAYBACK_PREPARED, 1, L"One", L"Artist" };
        const PlaybackNotice playing { MC_PLAYBACK_PLAYING, 1, L"One", L"Artist" };
        const PlaybackNotice paused { MC_PLAYBACK_PAUSED, 1, L"One", L"Artist" };
        const PlaybackNotice next { MC_PLAYBACK_PLAYING, 2, L"One", L"Artist" };

        assert(!prepared.ChangedFrom(stopped, true, true));
        assert(!stopped.ChangedFrom(prepared, true, true));
        assert(playing.ChangedFrom(prepared, true, false));
        assert(!playing.ChangedFrom(stopped, false, false));
        assert(playing.ChangedFrom(stopped, true, false));
        assert(playing.ChangedFrom(stopped, false, true));
        assert(!playing.ChangedFrom(playing, true, true));
        assert(next.ChangedFrom(playing, true, false));
        assert(!next.ChangedFrom(playing, false, true));
        assert(!paused.ChangedFrom(playing, true, false));
        assert(paused.ChangedFrom(playing, false, true));
        assert(!playing.ChangedFrom(paused, true, false));
        assert(playing.ChangedFrom(paused, false, true));
        assert(!stopped.ChangedFrom(playing, true, false));
        assert(stopped.ChangedFrom(playing, false, true));
    }

    void CheckSettings() {
        /* a window without an icon cannot register a tray entry. it must
        remain reachable even if the user has enabled close to tray. */
        HWND window = CreateWindowW(L"STATIC", L"", WS_POPUP | WS_VISIBLE, -32000, -32000, 20, 20, nullptr, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        assert(window);
        PlayerTray tray;
        tray.Initialize(window);
        assert(!tray.CloseToTray() && !tray.NotificationsEnabled() && !tray.Hide());
        tray.Toggle(IDM_CLOSE_TO_TRAY);
        assert(tray.CloseToTray() && !tray.Hide() && IsWindowVisible(window));
        tray.Toggle(IDM_NOTIFY_TRACK);
        assert(tray.NotificationsEnabled());
        tray.Toggle(IDM_NOTIFY_STATE);
        tray.Toggle(IDM_NOTIFY_TRACK);
        PlayerTray loaded;
        loaded.Initialize(window);
        assert(loaded.CloseToTray() && loaded.NotificationsEnabled());
        CMenu menu;
        assert(menu.CreatePopupMenu());
        loaded.AppendSettings(menu);
        HMENU options = GetSubMenu(menu, 0);
        assert(options && GetMenuItemCount(options) == 3);
        assert(GetMenuState(options, IDM_CLOSE_TO_TRAY, MF_BYCOMMAND) & MF_CHECKED);
        assert(!(GetMenuState(options, IDM_NOTIFY_TRACK, MF_BYCOMMAND) & MF_CHECKED));
        assert(GetMenuState(options, IDM_NOTIFY_STATE, MF_BYCOMMAND) & MF_CHECKED);
        loaded.Toggle(IDM_NOTIFY_STATE);
        assert(!loaded.NotificationsEnabled());
        DestroyWindow(window);
    }
}

int wmain() {
    CheckNotifications();
    GUID id {};
    wchar_t suffix[40] {};
    assert(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, suffix, _countof(suffix)));
    const auto directory = std::filesystem::temp_directory_path() / (std::wstring(L"musikcube-tray-") + suffix);
    assert(std::filesystem::create_directory(directory));
    assert(SetEnvironmentVariableW(L"APPDATA", directory.c_str()));
    CheckSettings();
    std::filesystem::remove_all(directory);
}
