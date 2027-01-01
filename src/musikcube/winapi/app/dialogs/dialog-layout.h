#pragma once
#include <windows.h>
#include <string>

namespace DialogLayout {
    inline constexpr const wchar_t* UriStates[] { L"Stopped", L"Buffering", L"Playing", L"Paused", L"Finished",
        L"Failed" };
    inline constexpr wchar_t UnknownState[] = L"Unknown";

    void Appearance(HWND dialog);
    void Name(HWND dialog);
    void ServerSettings(HWND dialog);
    void Connections(HWND dialog);
    void SmartPlaylist(HWND dialog, const std::wstring& refresh);
    void Audio(HWND dialog);
    void LocalLibraries(HWND dialog);
    void Uri(HWND dialog);
    void Message(HWND dialog, const std::wstring& text, int id);
    void Equalizer(HWND dialog, int minimumWidth = 0);
}
