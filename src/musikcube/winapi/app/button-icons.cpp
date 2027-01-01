#include "button-icons.h"
#include "app/settings/localization.h"
#include "shared/drawing/icon-cache.h"
#include <commctrl.h>

void ButtonIcons::Attach(HWND parent, std::array<HWND, Count> handles) {
    buttons = handles;
    HWND tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP, CW_USEDEFAULT,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    const auto remote = Localize(L"remote_libraries") + L" (Ctrl+Shift+K)";
    const wchar_t* labels[] { L"Settings", L"Equalizer", L"Visualizers", L"Shuffle", L"Repeat", L"Mute / unmute",
        L"Previous track", L"Play / pause", L"Stop", L"Next track", remote.c_str() };
    for (size_t i = 0; i < buttons.size(); ++i) {
        TOOLINFOW tool { sizeof(tool) };
        tool.hwnd = parent;
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.uId = (UINT_PTR) buttons[i];
        tool.lpszText = const_cast<wchar_t*>(labels[i]);
        SendMessageW(tips, TTM_ADDTOOLW, 0, (LPARAM) &tool);
    }
}

void ButtonIcons::Resize(int size, int toolbarSize) {
    std::array<int, Count> next;
    next.fill(size);
    next[Settings] = next[Equalizer] = toolbarSize;
    next[Connections] = toolbarSize;

    if (pixels != next) {
        pixels = next;
        Refresh();
    }
}

int ButtonIcons::Size(HWND button) const {
    for (size_t i = 0; i < buttons.size(); ++i) {
        if (buttons[i] == button) {
            return pixels[i];
        }
    }

    return 0;
}

void ButtonIcons::Refresh() {
    for (size_t i = 0; i < this->buttons.size(); ++i) {
        this->Draw(i);
    }
}

void ButtonIcons::Draw(size_t i) {
    // The tab strip draws the Connections glyph at the same scale as its arrows.
    if (!symbols[i]) {
        return;
    }

    HICON icon = wtl::LoadThemedIcon(this->symbols[i], this->pixels[i]);
    SendMessageW(this->buttons[i], BM_SETIMAGE, IMAGE_ICON, reinterpret_cast<LPARAM>(icon));
}

void ButtonIcons::PlaybackState(bool playing, bool muted, bool repeatOne) {
    auto update = [&](size_t index, const wchar_t* name) {
        if (wcscmp(this->symbols[index], name) != 0) {
            this->symbols[index] = name;
            this->Draw(index);
        }
    };

    update(PlayPause, playing ? L"media-playback-pause" : L"media-playback-start");
    update(Mute, muted ? L"audio-volume-muted" : L"audio-volume-high");
    update(Repeat, repeatOne ? L"media-playlist-repeat-song" : L"media-playlist-repeat");
}
