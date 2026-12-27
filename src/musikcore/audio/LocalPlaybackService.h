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

#include <musikcore/detail/state-version.hpp>
#include <musikcore/support/LastFm.h>
#include <musikcore/audio/PlaybackQueue.h>

#include <musikcore/library.hpp>
#include <musikcore/library/LibraryService.h>
#include <musikcore/audio/ITransport.h>
#include <musikcore/support/Settings.h>
#include <musikcore/message.hpp>
#include "IPlaybackService.h"

#include <atomic>
#include <deque>
#include <map>
#include <set>
#include <mutex>
#include <span>
#include <thread>
#include <functional>

namespace musik { namespace core { namespace audio {

    class PlaybackEvents;

    /* plays audio on this machine. the queue supplies the tracks and the transport drives the output device. */
    class LocalPlaybackService final : public IPlaybackService, public musik::core::runtime::IMessageTarget {
        enum MessageType {
            MESSAGE_STREAM_EVENT = 1000,
            MESSAGE_PLAYBACK_EVENT = 1001,
            MESSAGE_PREPARE_NEXT_TRACK = 1002,
            MESSAGE_VOLUME_CHANGED = 1003,
            MESSAGE_TIME_CHANGED = 1004,
            MESSAGE_MODE_CHANGED = 1005,
            MESSAGE_NOTIFY_EDITED = 1007,
            MESSAGE_SEEK = 1009,
            MESSAGE_RELOAD_OUTPUT = 1010,
            MESSAGE_LOAD_PLAYBACK_CONTEXT = 1011,
            MESSAGE_MARK_TRACK_PLAYED = 1012,
            MESSAGE_MARK_TRACK_PLAYING = 1014,
            MESSAGE_SOURCE_CHANGED,
            MESSAGE_METADATA_TIMEOUT,
        };


    public:
        mc_playback_status GetStatus() const override;
        mc_result GetState(mc_playback_state& playbackState) override;
        mc_result CurrentTrack(mc_track_ref& track) override;
        mc_result CurrentMetadata(mc_track_page& page) override;
        mc_result GetQueueSnapshot(mc_play_queue& queue) override;
        mc_result Control(mc_playback_command command) override;
        mc_result Play(const TrackListData& tracks, size_t index) override;
        mc_result Insert(const TrackListData& tracks, mc_playback_track_action placement) override;
        mc_result ReplaceQueue(const TrackListData& tracks) override;
        mc_result HotSwapQueue(const TrackListData& tracks, size_t index) override;
        mc_result PlayQueueEntry(const mc_play_queue& queue, size_t index) override;
        mc_result MoveQueueEntry(const mc_play_queue& queue, size_t from, size_t to) override;
        mc_result RemoveQueueEntry(const mc_play_queue& queue, size_t index) override;
        mc_result ClearQueue() override;
        void Retire() override;

        PlaybackQueue& Queue() noexcept { return playQueue; }

        /* Published on the service queue's dispatcher. */
        api::Subscriptions<size_t, std::optional<api::Track>> TrackChanged;
        api::Subscriptions<musik::core::audio::PlaybackState> PlaybackStateChanged;
        api::Subscriptions<> QueueEdited;

        LocalPlaybackService(musik::core::runtime::IMessageQueue& messageQueue, musik::core::LibraryService::Shared library,
            std::shared_ptr<musik::core::audio::ITransport> transport);

        LocalPlaybackService(musik::core::runtime::IMessageQueue& messageQueue, musik::core::LibraryService::Shared library);

        ~LocalPlaybackService() override;

        /* Restore settings and the saved queue before publishing playback to callers. */
        void Initialize();

        /* IMessageTarget */
        void ProcessMessage(musik::core::runtime::IMessage& message) override;

        /* playback commands and state. */
        void Play(size_t index, std::optional<StateVersion> expectedQueueVersion = {});
        bool Next();
        bool Previous();
        void Shutdown();
        void Stop();
        musik::core::audio::RepeatMode GetRepeatMode() { return this->repeatMode; }
        void SetRepeatMode(musik::core::audio::RepeatMode mode);
        void ToggleRepeatMode();
        musik::core::audio::PlaybackState GetPlaybackState();
        double GetVolume();
        mc_result SetVolume(double vol) override;
        mc_result Pause();
        mc_result Resume();
        mc_result PauseOrResume();
        bool IsMuted();
        void ToggleMute();
        double GetPosition();
        mc_result SetPosition(double seconds) override;
        double GetDuration();
        musik::core::audio::TimeChangeMode GetTimeChangeMode() noexcept;
        void SetTimeChangeMode(musik::core::audio::TimeChangeMode) noexcept;

        std::optional<api::Track> GetActiveTrack(library::Library::Shared* trackLibrary = nullptr);
        mc_result PlayOrderedIds(const library::Library::Shared& trackLibrary, std::span<const int64_t> ids, size_t index);

        void Prepare(size_t index, double position = 0.0f);
        std::optional<api::Track> GetPlaying();
        void RestoreSession(const library::Library::Shared& source);
        std::weak_ptr<PlaybackEvents> Events() const { return apiEvents; }

        musik::core::audio::StreamState GetStreamState() { return this->transport->GetStreamState(); }

    private:
        struct ResumePoint {
            uint64_t token;
            double position;
            bool starting = false;
        };

        struct Stream {
            StreamId id;
            uint64_t token;
            size_t index;
            library::Library::Shared library;
            api::Track track;
            bool automatic = false;
            bool credited = false;

            PlaybackQueue::Entry Entry() const {
                return { .id = this->track.Id(), .library = this->library, .uuid = {}, .token = this->token };
            }
        };

        struct Start {
            ITransport::StartMode mode;
            double position;
            std::function<void()> started;
        };

        struct Lookup {
            PlaybackQueue::Entry entry;
            size_t index;
            /* a prefetch has no playback command to run. */
            std::optional<Start> start;
        };

        struct CachedTrack {
            api::Track track;
            std::weak_ptr<const library::Library> library;
        };

        void QueueChanged(PlaybackQueue::Change change);
        void ResolveTrack(Lookup request);
        void TrackReady(Lookup request, const api::Track& track);
        void LookupFailed(const Lookup& request, const char* reason);
        void CancelLookup();
        bool Starting() const;
        void Skip(uint64_t token);
        void Promote();
        void CancelPendingSeek();
        void InvalidateDisconnectedLibrary();
        void ObserveSources();
        void TryResume();
        mc_result Replace(const TrackListData& tracks, std::optional<size_t> hint);

        bool SelectConfiguredTransport();
        void BindTransportEvents();

        void OnStreamEvent(StreamState eventType, StreamId streamId);
        void OnPlaybackEvent(musik::core::audio::PlaybackState eventType, StreamId streamId);
        void PublishTrack(bool playing = false);
        void OnVolumeChanged();
        void OnTimeChanged(double time);

        void SavePlaybackContext();
        void FadeOutOnShutdown();
        void PrepareNextTrack(uint64_t failed = 0);
        void ReconcileNext();
        void MarkTrackAsPlayed(int64_t trackId);

        void PlayAt(size_t index, ITransport::StartMode mode, double position = 0, std::function<void()> started = {},
            std::optional<StateVersion> queueVersion = {});

        musik::core::audio::ITransport::Gain GainForTrack(const api::Track& track);

        ITransport::Connections transportConnections;
        lastfm::PlaybackReports lastFm;

        struct LibraryEvents {
            api::Subscriptions<LibraryService::ConnectionState>::Connection connection;
            api::Subscriptions<int>::Connection indexed;
            api::Subscriptions<int>::Connection cancelled;
        };

        std::map<LibraryService::Shared, LibraryEvents> sourceChanges;
        std::atomic<bool> metadataInvalidated { false };
        api::Subscriptions<>::Connection outputReload;

        bool stopped = false;
        bool lookupFailed = false;
        std::mutex playingTrackMutex;
        std::shared_ptr<PlaybackEvents> apiEvents;
        PlaybackQueue playQueue;
        std::optional<std::string> originalSession;
        std::weak_ptr<LibraryService> configuredLibrary;
        std::optional<ResumePoint> pendingRestore;
        std::map<std::string, std::vector<int64_t>> unresolved;
        std::map<std::string, library::Library::Shared> verifying;
        std::set<uint64_t> skipped;
        std::deque<CachedTrack> recentTracks;
        std::shared_ptr<Lookup> pending;
        std::shared_ptr<Stream> active;
        std::shared_ptr<Stream> next;
        /* the last stream confirmed by the transport can differ from
        the one we just asked it to open. */
        std::shared_ptr<const Stream> published;

        std::shared_ptr<musik::core::Settings> playbackPrefs;
        std::shared_ptr<musik::core::Settings> appPrefs;

        std::shared_ptr<musik::core::audio::ITransport> transport;
        std::optional<TransportType> configuredTransport;
        ITransport::StartMode requestedStartMode { ITransport::StartMode::Immediate };

        musik::core::audio::RepeatMode repeatMode;
        musik::core::audio::TimeChangeMode timeChangeMode;

        double seekPosition;

        musik::core::runtime::IMessageQueue& messageQueue;
    };

}}}
