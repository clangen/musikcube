#pragma once
#include <windows.h>
#include <array>

class ButtonIcons {
public:
    enum Index : size_t {
        Settings,
        Equalizer,
        Visualizers,
        Shuffle,
        Repeat,
        Mute,
        Previous,
        PlayPause,
        Stop,
        Next,
        Connections,
        Count
    };
    void Attach(HWND parent, std::array<HWND, Count> buttons);
    void Resize(int size, int toolbarSize);
    int Size(HWND button) const;
    void Refresh();
    void PlaybackState(bool playing, bool muted, bool repeatOne);

private:
    std::array<HWND, Count> buttons {};
    std::array<int, Count> pixels {};
    std::array<const wchar_t*, Count> symbols { L"configure", L"equalizer", L"view-media-visualization",
        L"media-playlist-shuffle", L"media-playlist-repeat", L"audio-volume-high", L"media-skip-backward",
        L"media-playback-start", L"media-playback-stop", L"media-skip-forward", nullptr };
    void Draw(size_t i);
};
