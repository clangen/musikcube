#pragma once
#include "shared/wtl-controls.h"
#include "shared/controls/tray-icon.h"
#include <atluser.h>
#include <musikcore/playback.hpp>
#include <string>

struct PlaybackNotice {
    mc_playback_transport_state state = MC_PLAYBACK_STOPPED;
    int64_t track = 0;
    std::wstring title, artist;

    bool ChangedFrom(const PlaybackNotice& previous, bool tracks, bool states) const;
};

class PlayerTray {
public:
    void Initialize(HWND window);
    void AppendSettings(HMENU menu) const;
    void Toggle(WORD command);
    bool CloseToTray() const { return this->closeToTray; }
    bool NotificationsEnabled() const { return this->notifyTrack || this->notifyState; }
    bool Hide();
    void Restore();
    void Remove() { this->icon.Remove(); }
    void UpdatePlayback(musik::core::api::Playback* playback, bool notify);

private:
    bool EnsureIcon();

    HWND owner = nullptr;
    CMenu menu;
    wtl::TrayIcon icon;
    bool closeToTray = false;
    bool notifyTrack = false;
    bool notifyState = false;
    PlaybackNotice previous;
};
