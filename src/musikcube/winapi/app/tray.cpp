#include "tray.h"
#include "app/settings/localization.h"
#include "resources/resources.h"
#include "shared/text/encoding.h"
#include <musikcore/settings.hpp>

namespace api = musik::core::api;

namespace {
    constexpr auto CloseKey = "WtlCloseToTray";
    constexpr auto TrackKey = "WtlNotifyTrackChange";
    constexpr auto StateKey = "WtlNotifyPlaybackState";

}

bool PlaybackNotice::ChangedFrom(const PlaybackNotice& previous, bool tracks, bool states) const {
    if (this->state == MC_PLAYBACK_PREPARED) {
        return false;
    }
    if (states && this->state != previous.state &&
        !(previous.state == MC_PLAYBACK_PREPARED && this->state == MC_PLAYBACK_STOPPED))
    {
        return true;
    }
    return tracks && this->state != MC_PLAYBACK_STOPPED && (this->track || !this->title.empty()) &&
        (this->track != previous.track || this->title != previous.title || this->artist != previous.artist ||
            previous.state == MC_PLAYBACK_PREPARED);
}

void PlayerTray::Initialize(HWND window) {
    this->owner = window;
    try {
        const api::Settings settings(MC_SETTINGS_APPLICATION);
        this->closeToTray = settings.GetBool(CloseKey);
        this->notifyTrack = settings.GetBool(TrackKey);
        this->notifyState = settings.GetBool(StateKey);
    }
    catch (const api::Error&) {
        /* all tray features are opt-in. */
    }
    if (this->NotificationsEnabled()) {
        this->EnsureIcon();
    }
}

void PlayerTray::AppendSettings(HMENU menu) const {
    HMENU options = CreatePopupMenu();
    const auto toggle = [options](WORD id, const wchar_t* key, bool checked) {
        AppendMenuW(options, MF_STRING | (checked ? MF_CHECKED : 0), id, Localize(key).c_str());
    };
    toggle(IDM_CLOSE_TO_TRAY, L"close_to_tray", this->closeToTray);
    toggle(IDM_NOTIFY_TRACK, L"notify_track_change", this->notifyTrack);
    toggle(IDM_NOTIFY_STATE, L"notify_playback_state", this->notifyState);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(options), Localize(L"system_tray").c_str());
}

void PlayerTray::Toggle(WORD command) {
    switch (command) {
        case IDM_CLOSE_TO_TRAY:
            this->closeToTray = !this->closeToTray;
            break;
        case IDM_NOTIFY_TRACK:
            this->notifyTrack = !this->notifyTrack;
            break;
        case IDM_NOTIFY_STATE:
            this->notifyState = !this->notifyState;
            break;
        default:
            return;
    }
    if (this->NotificationsEnabled()) {
        this->EnsureIcon();
    }
    else if (IsWindowVisible(this->owner)) {
        this->icon.Remove();
    }

    try {
        api::Settings settings(MC_SETTINGS_APPLICATION);
        settings.Write({ api::Setting(CloseKey, this->closeToTray), api::Setting(TrackKey, this->notifyTrack),
            api::Setting(StateKey, this->notifyState) });
        if (settings.Save() == MC_OK) {
            return;
        }
    }
    catch (const api::Error&) {
        /* keep the current session's choices if the store is unavailable. */
    }
    MessageBoxW(this->owner, Localize(L"tray_save_failed").c_str(), L"musikcube", MB_OK | MB_ICONWARNING);
}

bool PlayerTray::EnsureIcon() {
    if (this->icon.Installed()) {
        return true;
    }
    if (!this->menu.IsMenu()) {
        if (!this->menu.CreatePopupMenu() ||
            !this->menu.AppendMenu(MF_STRING, IDM_TRAY_RESTORE, Localize(L"restore").c_str()) ||
            !this->menu.AppendMenu(MF_STRING, IDM_EXIT, Localize(L"exit").c_str()))
        {
            if (this->menu.IsMenu()) {
                this->menu.DestroyMenu();
            }
            return false;
        }
    }
    const auto smallIcon = reinterpret_cast<HICON>(SendMessageW(this->owner, WM_GETICON, ICON_SMALL, 0));
    return this->icon.Show(this->owner, smallIcon, L"musikcube", IDM_TRAY_RESTORE, this->menu);
}

bool PlayerTray::Hide() {
    if (!this->closeToTray || !this->EnsureIcon()) {
        return false;
    }
    ShowOwnedPopups(this->owner, FALSE);
    ShowWindow(this->owner, SW_HIDE);
    return true;
}

void PlayerTray::Restore() {
    if (!this->NotificationsEnabled()) {
        this->icon.Remove();
    }
    ShowWindow(this->owner, IsIconic(this->owner) ? SW_RESTORE : SW_SHOW);
    ShowOwnedPopups(this->owner, TRUE);
    SetForegroundWindow(this->owner);
}

void PlayerTray::UpdatePlayback(api::Playback* playback, bool notify) {
    if (!this->NotificationsEnabled()) {
        return;
    }
    const auto state = playback ? playback->State() : std::nullopt;
    if (!state) {
        this->previous = {};
        return;
    }
    /* the transport can report stopped while the next track buffers. */
    if (state->transport_state == MC_PLAYBACK_STOPPED &&
        (state->stream == MC_PLAYBACK_STREAM_BUFFERING || state->stream == MC_PLAYBACK_STREAM_BUFFERED))
    {
        return;
    }
    PlaybackNotice current;
    current.state = state->transport_state;
    if (current.state != MC_PLAYBACK_STOPPED) {
        if (auto track = playback->CurrentTrackMetadata()) {
            current.track = track->Id();
            current.title = wtl::Wide(track->Title());
            current.artist = wtl::Wide(track->Artist());
        }
    }
    if (notify && current.ChangedFrom(this->previous, this->notifyTrack, this->notifyState) && this->EnsureIcon()) {
        const auto key = current.state == MC_PLAYBACK_PLAYING ? L"playing"
            : current.state == MC_PLAYBACK_PAUSED             ? L"paused"
                                                              : L"stopped";
        const auto& track = current.state == MC_PLAYBACK_STOPPED ? this->previous : current;
        auto message = track.title;
        if (!track.artist.empty()) {
            if (!message.empty()) {
                message += L" \u2014 ";
            }
            message += track.artist;
        }
        const auto caption = Localize(key);
        if (message.empty()) {
            this->icon.Notify(L"musikcube", caption.c_str());
        }
        else {
            this->icon.Notify(caption.c_str(), message.c_str());
        }
    }
    this->previous = std::move(current);
}
