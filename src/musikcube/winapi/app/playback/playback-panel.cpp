#include "shared/theme/theme.h"
#include "shared/drawing/panel.h"
#include <cwctype>
#include <dwmapi.h>
#include "playback-panel.h"
#include "mini-visual.h"
#include "shared/controls/slider.h"
#include "app/settings/localization.h"
#include "shared/text/encoding.h"
#include <algorithm>
#include <cmath>

namespace api = musik::core::api;

namespace {
    void SetTextIfChanged(CWindow window, const std::wstring& text) {
        int length = window.GetWindowTextLength();

        if (length == static_cast<int>(text.size())) {
            std::wstring current(length + 1, L'\0');
            window.GetWindowText(current.data(), length + 1);
            current.resize(length);

            if (current == text) {
                return;
            }
        }

        window.SetWindowText(text.c_str());
    }
}

std::wstring PlaybackPanel::Time(double seconds) {
    int total = static_cast<int>(std::clamp(seconds, 0., 2147483646.));
    wchar_t text[32] {};
    swprintf_s(text, L"%d:%02d", total / 60, total % 60);

    return text;
}

void PlaybackPanel::DisplayTime(const mc_playback_state& playbackState) {
    this->snapshot = playbackState;
    if (!wtl::Slider::Tracking(this->position)) {
        SetTextIfChanged(elapsed, Time(playbackState.position));
    }

    SetTextIfChanged(durationLabel, Time(playbackState.duration));

    if (!wtl::Slider::Tracking(this->position)) {
        position.SetPos(
            playbackState.duration > 0 ? (int) (SeekSteps * playbackState.position / playbackState.duration) : 0);
    }
}

void PlaybackPanel::Update(api::Context& context, api::Playback* playback, CWindow frame, CWindow status) {
    const auto state = playback ? playback->State() : std::nullopt;
    for (HWND control : { this->previous.m_hWnd, this->playPause.m_hWnd, this->stop.m_hWnd, this->next.m_hWnd,
             this->shuffle.m_hWnd, this->repeat.m_hWnd, this->mute.m_hWnd, this->volume.m_hWnd })
    {
        ::EnableWindow(control, state.has_value());
    }

    const mc_playback_state stopped = MC_PLAYBACK_STATE_DEFAULT;
    const auto playbackState = state.value_or(stopped);
    this->available = state.has_value();
    this->position.EnableWindow(this->available && playbackState.duration > 0);
    auto labelText = playbackState.transport_state == MC_PLAYBACK_PLAYING ? L"Pause" : L"Play";

    if (labelText != playbackLabel) {
        playbackLabel = labelText;
        playPause.SetWindowText(labelText);
    }

    bool playing = playbackState.transport_state == MC_PLAYBACK_PLAYING;
    const bool active = playbackState.transport_state != MC_PLAYBACK_STOPPED;
    if (hasActiveTrack != active) {
        // Paused and stopped both show the Play icon, but only paused is highlighted.
        hasActiveTrack = active;
        playPause.Invalidate(FALSE);
    }
    if (playing != isPlaying) {
        isPlaying = playing;
        status.Invalidate(FALSE);

        if (playing) {
            frame.SetTimer(ClockTimer, ClockIntervalMs);
        }
        else {
            frame.KillTimer(ClockTimer);
        }
    }

    DisplayTime(playbackState);

    if (GetCapture() != volume.m_hWnd) {
        const int percent = (int) std::lround(playbackState.volume * 100);
        this->volume.SetPos(percent);
        this->DisplayVolume(percent);
    }

    toolIcons.PlaybackState(playing, playbackState.muted, playbackState.repeat == MC_PLAYBACK_REPEAT_TRACK);

    if (shuffleActive != !!playbackState.shuffled) {
        shuffleActive = !!playbackState.shuffled;
        shuffle.Invalidate(FALSE);
    }

    if (muteActive != !!playbackState.muted) {
        muteActive = !!playbackState.muted;
        mute.Invalidate(FALSE);
    }

    bool repeating =
        playbackState.repeat == MC_PLAYBACK_REPEAT_TRACK || playbackState.repeat == MC_PLAYBACK_REPEAT_LIST;
    if (repeatActive != repeating) {
        repeatActive = repeating;
        repeat.Invalidate(FALSE);
    }

    SetTextIfChanged(mute, playbackState.muted ? L"Unmute" : L"Mute");
    SetTextIfChanged(shuffle, playbackState.shuffled ? L"Shuffle on" : L"Shuffle");
    SetTextIfChanged(repeat,
        playbackState.repeat == MC_PLAYBACK_REPEAT_TRACK      ? L"Repeat 1"
            : playbackState.repeat == MC_PLAYBACK_REPEAT_LIST ? L"Repeat all"
                                                              : L"Repeat");
    const bool waiting =
        playbackState.transport_state == MC_PLAYBACK_PAUSED || playbackState.transport_state == MC_PLAYBACK_PREPARED;
    const bool buffering = !waiting &&
        (playbackState.stream == MC_PLAYBACK_STREAM_BUFFERING || playbackState.stream == MC_PLAYBACK_STREAM_BUFFERED);
    auto metadata = playback && (this->hasActiveTrack || buffering) ? playback->CurrentTrackMetadata() : std::nullopt;

    // A restored session can be ready to resume before the SDK exposes its metadata.
    const bool loading = buffering || (playing && !metadata);
    const bool loadingChanged = loading != this->loadingTrack;
    const bool titlePresenceChanged = metadata.has_value() != this->hasMetadata;
    this->hasMetadata = metadata.has_value();
    this->loadingTrack = loading;
    auto label = metadata ? wtl::Wide(metadata->Title()) : Localize(loading ? L"loading_track" : L"nothing_playing");
    auto trimCredit = [](std::wstring name) {
        size_t first = 0;
        size_t end = name.size();

        while (first < end && std::iswspace(name[first])) {
            ++first;
        }

        while (end > first && std::iswspace(name[end - 1])) {
            --end;
        }

        return name.substr(first, end - first);
    };

    auto artist = metadata ? trimCredit(wtl::Wide(metadata->Artist())) : std::wstring {};
    auto album = metadata ? trimCredit(wtl::Wide(metadata->Album())) : std::wstring {};

    // Only a track in the selected library can highlight a browser row.
    // The transport can still show display-only metadata or a foreign track.
    const auto track = metadata ? playback->CurrentTrack() : std::nullopt;
    const auto selected = track ? context.GetLibrary() : std::nullopt;
    if (metadata && track && selected && track->GetLibrary().SameLibrary(*selected)) {
        playingId = track->Id();
        playingArtist = metadata->Artist();
        playingAlbum = metadata->Album();
        playingGenre = metadata->Genre();
    }
    else if (playingId) {
        playingId = 0;
        playingArtist.clear();
        playingAlbum.clear();
        playingGenre.clear();
    }

    const bool creditsChanged = artist != this->creditArtist || album != this->creditAlbum;

    if (creditsChanged) {
        this->creditArtist = std::move(artist);
        this->creditAlbum = std::move(album);
        std::wstring text;

        if (!this->creditArtist.empty()) {
            text = L"by " + this->creditArtist;
        }

        if (!this->creditAlbum.empty()) {
            if (!text.empty()) {
                text += L"  ";
            }

            text += L"from the album " + this->creditAlbum;
        }

        this->credits.SetWindowText(text.c_str());
        this->credits.Invalidate(FALSE);
    }

    if (label != songLabel || creditsChanged || loadingChanged || titlePresenceChanged) {
        songLabel = label;
        DwmInvalidateIconicBitmaps(frame);
        this->nowPlaying.SetWindowText(label.c_str());
        this->nowPlaying.Invalidate(FALSE);
        frame.SetWindowText(metadata
                ? (L"[" + wtl::Wide(metadata->Title()) + L" - " + wtl::Wide(metadata->Artist()) + L"] musikcube")
                      .c_str()
                : L"musikcube");
    }
}

void PlaybackPanel::SyncMeters(
    api::Context& context, CWindow frame, bool mainVisible, bool miniVisible, bool thumbnailVisible) {
    const bool compactMeter = miniVisible || thumbnailVisible;
    if (!mainVisible && this->mainMeter) {
        this->spectrum.Clear();
    }
    if (!compactMeter && this->miniMeter) {
        this->miniSpectrum.Clear();
    }
    this->mainMeter = mainVisible;
    this->miniMeter = compactMeter;

    /* keep one FFT stream. use the faster cadence only while Explorer
    requests frames, then return to the normal player refresh rate. */
    const UINT interval = thumbnailVisible ? ThumbnailIntervalMs : SpectrumIntervalMs;
    const bool visible = mainVisible || compactMeter;
    const bool capture = visible && this->isPlaying;
    const bool changed = capture != this->spectrumActive;
    if (changed && mc_visualizer_set_spectrum_enabled(context.Get(), capture) == MC_OK) {
        this->spectrumActive = capture;
    }

    if (!visible) {
        frame.KillTimer(SpectrumTimer);
    }
    else if (changed || interval != this->meterInterval) {
        this->meterInterval = interval;
        frame.SetTimer(SpectrumTimer, interval);
    }
}

void PlaybackPanel::TickSpectrum(api::Context& context, CWindow frame, CWindow status) {
    /* read the FFT once per tick. the two panels use different band
    widths and decay independently after capture stops. */
    SpectrumSample sample;
    if (this->spectrumActive && !sample.Read(context.Get())) {
        return;
    }
    bool active = false;
    if (this->mainMeter) {
        RECT bounds {};
        status.GetClientRect(&bounds);
        active = this->spectrum.Update(sample, MulDiv(bounds.right, USER_DEFAULT_SCREEN_DPI, GetDpiForWindow(frame)));
        status.Invalidate(FALSE);
    }
    if (this->miniMeter) {
        active |= this->miniSpectrum.Update(sample, mini::Width, true);
    }
    if (!this->spectrumActive && !active) {
        frame.KillTimer(SpectrumTimer);
    }
}

void PlaybackPanel::StopTimers(api::Context& context, CWindow frame) {
    frame.KillTimer(ClockTimer);
    frame.KillTimer(SpectrumTimer);

    if (spectrumActive) {
        mc_visualizer_set_spectrum_enabled(context.Get(), false);
    }
}

void PlaybackPanel::DisplayVolume(int percent) {
    if (this->displayedVolume != percent) {
        this->displayedVolume = percent;
        this->volumePercent.SetWindowText((std::to_wstring(percent) + L"%").c_str());
    }
}

void PlaybackPanel::DrawTrackInfo(const DRAWITEMSTRUCT& item, HFONT regular, HFONT bold) const {
    const auto bounds = item.rcItem;
    wtl::PaintPanel(item.hwndItem, item.hDC, bounds, [&](HDC output) {
        const auto& palette = wtl::Theme::Current();
        wtl::FillPanel(item.hwndItem, output, bounds, palette.background);
        SetBkMode(output, TRANSPARENT);
        SetTextColor(output, palette.foreground);
        constexpr UINT format = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;

        RECT remaining = bounds;
        auto draw = [&](std::wstring_view text, HFONT font) {
            if (remaining.left >= remaining.right) {
                return;
            }

            SelectObject(output, font);
            const int length = static_cast<int>(text.size());
            SIZE extent {};
            GetTextExtentPoint32W(output, text.data(), length, &extent);
            RECT line = remaining;
            wtl::DrawPanelText(item.hwndItem, output, text.data(), length, line, format);
            remaining.left += extent.cx;
        };

        if (item.hwndItem == this->nowPlaying.m_hWnd) {
            if (this->hasMetadata) {
                draw(this->loadingTrack ? L"loading " : L"now playing ", regular);
                draw(this->songLabel, bold);
            }
            else {
                draw(this->songLabel, regular);
            }

            return;
        }

        if (!this->creditArtist.empty()) {
            draw(L"by ", regular);
            draw(this->creditArtist, bold);
        }

        if (!this->creditAlbum.empty()) {
            draw(this->creditArtist.empty() ? L"from the album " : L"  from the album ", regular);
            draw(this->creditAlbum, bold);
        }
    });
}
