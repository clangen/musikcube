//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#pragma once

#include <musikcore/support/LastFm.h>
#include <musikcore/audio/PlaybackQueue.h>

#include <musikcore/library.hpp>
#include <musikcore/library/LibraryService.h>
#include <musikcore/audio/MasterTransport.h>
#include <musikcore/support/Settings.h>
#include <musikcore/message.hpp>
#include <musikcore/playback.h>

#include <mutex>
#include <span>
#include <thread>
#include <functional>

namespace musik { namespace core { namespace audio {

    class PlaybackEvents;

    /* runs one playback session. when a caller plays a queue row, the service resolves its track
    in the selected library, starts the transport and reports playback changes to listeners. */
    class PlaybackService : public musik::core::runtime::IMessageTarget {
        enum MessageType {
            MESSAGE_STREAM_EVENT = 1000,
            MESSAGE_PLAYBACK_EVENT = 1001,
            MESSAGE_PREPARE_NEXT_TRACK = 1002,
            MESSAGE_VOLUME_CHANGED = 1003,
            MESSAGE_TIME_CHANGED = 1004,
            MESSAGE_MODE_CHANGED = 1005,
            MESSAGE_SHUFFLED = 1006,
            MESSAGE_NOTIFY_EDITED = 1007,
            MESSAGE_NOTIFY_RESET = 1008,
            MESSAGE_SEEK = 1009,
            MESSAGE_RELOAD_OUTPUT = 1010,
            MESSAGE_LOAD_PLAYBACK_CONTEXT = 1011,
            MESSAGE_MARK_TRACK_PLAYED = 1012,
            MESSAGE_NEXT_TRACK_EDITED = 1013,
            MESSAGE_MARK_TRACK_PLAYING = 1014,
        };

        class StreamMessage;

    public:
        PlaybackQueue& Queue() noexcept { return playQueue; }

        /* Published on the service queue's dispatcher. */
        api::Subscriptions<size_t, std::optional<api::TrackView>> TrackChanged;
        api::Subscriptions<musik::core::audio::PlaybackState> PlaybackStateChanged;
        api::Subscriptions<> QueueEdited;

        PlaybackService(musik::core::runtime::IMessageQueue& messageQueue, musik::core::LibraryService::Shared library,
            std::shared_ptr<musik::core::audio::ITransport> transport);

        PlaybackService(musik::core::runtime::IMessageQueue& messageQueue, musik::core::LibraryService::Shared library);

        virtual ~PlaybackService();

        /* Restore settings and the saved queue before publishing playback to callers. */
        bool Initialize();

        /* IMessageTarget */
        void ProcessMessage(musik::core::runtime::IMessage& message) override;

        /* playback commands and state. */
        void Play(size_t index, std::optional<uint64_t> expectedRevision = {});
        bool Next();
        bool Previous();
        void Shutdown();
        void Stop();
        musik::core::audio::RepeatMode GetRepeatMode() { return this->repeatMode; }
        void SetRepeatMode(musik::core::audio::RepeatMode mode);
        void ToggleRepeatMode();
        musik::core::audio::PlaybackState GetPlaybackState();
        double GetVolume();
        void SetVolume(double vol);
        mc_result Pause();
        mc_result Resume();
        mc_result PauseOrResume();
        bool IsMuted();
        void ToggleMute();
        double GetPosition();
        void SetPosition(double seconds);
        double GetDuration();
        std::optional<api::TrackView> GetTrack(size_t index);
        musik::core::audio::TimeChangeMode GetTimeChangeMode() noexcept;
        void SetTimeChangeMode(musik::core::audio::TimeChangeMode) noexcept;
        void ReloadOutput();

        std::optional<api::TrackView> GetActiveTrack(library::LibraryView::Shared* trackLibrary = nullptr);
        mc_result PlayOrderedIds(const library::LibraryView::Shared& trackLibrary, std::span<const int64_t> ids, size_t row);

        void Prepare(size_t index, double position = 0.0f);
        std::optional<api::TrackView> GetPlaying();
        void SelectLibrary(musik::core::LibraryService::Shared library);
        void InvalidateDisconnectedLibrary();
        std::weak_ptr<PlaybackEvents> Events() const { return apiEvents; }

        musik::core::audio::StreamState GetStreamState() { return this->transport->GetStreamState(); }

    private:
        void OnStreamEvent(musik::core::audio::StreamState eventType, std::string uri);
        void OnPlaybackEvent(musik::core::audio::PlaybackState eventType);
        void OnTrackChanged(size_t pos, std::optional<api::TrackView> track);
        void OnVolumeChanged();
        void OnTimeChanged(double time);

        void SavePlaybackContext();
        void FadeOutOnShutdown();
        void PrepareNextTrack();
        void PrepareTrack(size_t index);
        void MarkTrackAsPlayed(int64_t trackId);

        void PlayAt(size_t index, ITransport::StartMode mode, double position = 0, std::function<void()> started = {},
            std::optional<uint64_t> revision = {});

        std::string UriForTrack(const api::TrackView& track);

        std::string UriAtIndex(size_t index);
        musik::core::audio::ITransport::Gain GainForTrack(const api::TrackView& track);

        ITransport::Connections transportConnections;
        lastfm::PlaybackReports lastFm;
        /* One-shot listener while the saved queue waits for its remote library. */
        api::Subscriptions<LibraryService::ConnectionState>::Connection restoreOnConnect;
        bool stopped = false;
        std::mutex playingTrackMutex;
        std::shared_ptr<PlaybackEvents> apiEvents;
        PlaybackQueue playQueue;
        api::Subscriptions<PlaybackQueue::Change>::Connection queueChanges;
        library::LibraryView::Shared playingTrackLibrary;

        std::shared_ptr<musik::core::Settings> playbackPrefs;
        std::shared_ptr<musik::core::Settings> appPrefs;
        std::optional<api::TrackView> playingTrack;

        std::shared_ptr<musik::core::audio::ITransport> transport;
        ITransport::StartMode requestedStartMode { ITransport::StartMode::Immediate };

        musik::core::audio::RepeatMode repeatMode;
        musik::core::audio::TimeChangeMode timeChangeMode;

        double seekPosition;

        musik::core::runtime::IMessageQueue& messageQueue;
    };

}}}
