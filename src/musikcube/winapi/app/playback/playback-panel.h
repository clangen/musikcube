#pragma once
#include "shared/wtl-controls.h"
#include "app/button-icons.h"
#include "spectrum.h"
#include <algorithm>
#include <musikcore/musikcore.hpp>

class PlaybackPanel {
public:
    static constexpr int SeekSteps = 1000;
    static constexpr UINT SpectrumTimer = 2;
    static constexpr UINT ClockTimer = 3;
    static constexpr UINT ClockIntervalMs = 200;
    static constexpr UINT SpectrumIntervalMs = 67;
    static constexpr UINT ThumbnailIntervalMs = 33;

    void SyncMeters(
        musik::core::api::Context& context, CWindow frame, bool mainVisible, bool miniVisible, bool thumbnailVisible);
    void TickSpectrum(musik::core::api::Context& context, CWindow frame, CWindow status);
    void StopTimers(musik::core::api::Context& context, CWindow frame);
    Spectrum spectrum, miniSpectrum;
    const std::wstring& Title() const { return this->songLabel; }
    const std::wstring& Artist() const { return this->creditArtist; }
    const std::wstring& Album() const { return this->creditAlbum; }
    bool available = false;
    mc_playback_state snapshot = MC_PLAYBACK_STATE_DEFAULT;
    void Update(
        musik::core::api::Context& context, musik::core::api::Playback* playback, CWindow frame, CWindow status);
    void DisplayTime(const mc_playback_state& playbackState);
    void DisplayVolume(int percent);
    void DrawTrackInfo(const DRAWITEMSTRUCT& item, HFONT regular, HFONT bold) const;
    static std::wstring Time(double seconds);
    int ClockLength() const {
        return std::max(this->elapsed.GetWindowTextLength(), this->durationLabel.GetWindowTextLength());
    }

    CStatic elapsed, durationLabel, credits, nowPlaying, volumeLabel, volumePercent;
    CButton previous, playPause, stop, next, shuffle, repeat, mute;
    CTrackBarCtrl position, volume;
    ButtonIcons toolIcons;
    int64_t playingId = 0;
    bool hasMetadata = false;
    std::string playingArtist, playingAlbum, playingGenre;
    bool isPlaying = false, hasActiveTrack = false, loadingTrack = false, spectrumActive = false;
    bool shuffleActive = false, repeatActive = false, muteActive = false;

private:
    bool mainMeter = false, miniMeter = false;
    UINT meterInterval = SpectrumIntervalMs;
    int displayedVolume = -1;
    std::wstring playbackLabel, songLabel, creditArtist, creditAlbum;
};
