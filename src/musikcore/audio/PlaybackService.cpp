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

#include <pch.hpp>

#include "PlaybackService.h"
#include <musikcore/api-impl/sdk/playback-events.h>
#include <musikcore/api-impl/sdk/library-handles.h>

#include <musikcore/playback.h>
#include <musikcore/debug.h>
#include <musikcore/audio/MasterTransport.h>
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/MarkTrackPlayedQuery.h>
#include <musikcore/library/query/PersistedPlayQueueQuery.h>
#include <musikcore/common/runtime/MessageQueue.h>
#include <musikcore/common/runtime/Message.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/audio/PlaybackGainSettings.h>
#include <cstdlib>
#include <thread>
#include <utility>
#include <cmath>
#include <musikcore/support/LastFm.h>

using namespace musik::core::library;
using namespace musik::core;
using namespace musik::core::prefs;
using namespace musik::core::sdk;
using namespace musik::core::runtime;
using namespace musik::core::audio;
using namespace musik::core::library::query;

using musik::core::LibraryService;
using musik::core::audio::ITransport;

#define PREVIOUS_GRACE_PERIOD 2.0f

class PlaybackService::StreamMessage : public Message {
public:
    StreamMessage(IMessageTarget* target, int eventType, const std::string& uri)
    : Message(target, MESSAGE_STREAM_EVENT, eventType, 0) {
        this->uri = uri;
    }

    std::string GetUri() { return this->uri; }

    int GetEventType() { return static_cast<int>(this->UserData1()); }

private:
    std::string uri;
};

#define POST(instance, type, user1, user2)                                                                             \
    this->messageQueue.Post(musik::core::runtime::Message::Create(instance, type, user1, user2));

#define POST_DELAYED(instance, type, user1, user2, afterMs)                                                            \
    this->messageQueue.Post(musik::core::runtime::Message::Create(instance, type, user1, user2), afterMs);

#define POST_STREAM_MESSAGE(instance, eventType, uri)                                                                  \
    this->messageQueue.Post(musik::core::runtime::IMessagePtr(new StreamMessage(instance, eventType, uri)));

static inline void loadSettings(ITransport& transport, PlaybackService& playback, Settings& prefs) {
    double volume = prefs.GetDouble(keys::Volume, 1.0f);
    volume = std::max(0.0f, std::min(1.0f, (float) volume));
    transport.SetVolume(volume);

    auto repeatMode = static_cast<RepeatMode>(prefs.GetInt(keys::RepeatMode, static_cast<int>(RepeatMode::None)));

    repeatMode = (repeatMode > RepeatMode::List || repeatMode < RepeatMode::None) ? RepeatMode::None : repeatMode;

    playback.SetRepeatMode(repeatMode);

    const auto timeChangeMode =
        static_cast<TimeChangeMode>(prefs.GetInt(keys::TimeChangeMode, static_cast<int>(TimeChangeMode::Scrub)));

    playback.SetTimeChangeMode(timeChangeMode);
}

static inline void saveSettings(PlaybackService& playback, Settings& prefs) {
    prefs.SetDouble(keys::Volume, playback.GetVolume());
    prefs.SetInt(keys::RepeatMode, static_cast<int>(playback.GetRepeatMode()));
    prefs.SetInt(keys::TimeChangeMode, static_cast<int>(playback.GetTimeChangeMode()));
}

PlaybackService::PlaybackService(
    IMessageQueue& messageQueue, LibraryService::Shared library, std::shared_ptr<ITransport> transport)
: apiEvents(std::make_shared<PlaybackEvents>(messageQueue))
, playQueue(library, this->apiEvents, messageQueue)
, playbackPrefs(Settings::ForComponent(components::Playback))
, appPrefs(Settings::ForComponent(components::Settings))
, transport(transport)
, repeatMode(RepeatMode::None)
, timeChangeMode(TimeChangeMode::Seek)
, seekPosition(-1.0f)
, messageQueue(messageQueue) {
    using Change = PlaybackQueue::Change;
    this->queueChanges = this->playQueue.Subscribe([this](Change change) {
        switch (change) {
            case Change::RowsEdited:
                POST(this, MESSAGE_NOTIFY_EDITED, 0, 0);
                break;
            case Change::NextRowEdited:
                POST(this, MESSAGE_NEXT_TRACK_EDITED, 0, 0);
                break;
            case Change::PrepareNextTrack:
                POST(this, MESSAGE_PREPARE_NEXT_TRACK, 0, 0);
                break;
            case Change::ShuffleChanged:
                POST(this, MESSAGE_SHUFFLED, 0, 0);
                break;
        }
    });
    this->transportConnections = { transport->StreamEvent.Subscribe([this](auto state, std::string uri) {
                                      this->OnStreamEvent(state, std::move(uri));
                                  }),
        transport->PlaybackEvent.Subscribe([this](auto state) {
            this->OnPlaybackEvent(state);
        }),
        transport->VolumeChanged.Subscribe([this] {
            this->OnVolumeChanged();
        }),
        transport->TimeChanged.Subscribe([this](double time) {
            this->OnTimeChanged(time);
        }) };
    messageQueue.Register(this);
    messageQueue.Post(Message::Create(this, MESSAGE_LOAD_PLAYBACK_CONTEXT));
}

PlaybackService::PlaybackService(IMessageQueue& messageQueue, LibraryService::Shared library)
: PlaybackService(messageQueue, library, std::make_shared<MasterTransport>()) {}

PlaybackService::~PlaybackService() {
    this->Shutdown();
}

bool PlaybackService::Initialize() {
    this->restoreOnConnect.Reset();
    this->messageQueue.Remove(this, MESSAGE_LOAD_PLAYBACK_CONTEXT);
    loadSettings(*this->transport, *this, *this->playbackPrefs);
    if (!this->appPrefs->GetBool(keys::SaveSessionOnExit, true)) {
        return true;
    }

    /* The saved queue lives in the local database even when the selected library is remote. */
    const auto prefs = Settings::ForComponent(components::Session);
    const auto query = std::shared_ptr<PersistedPlayQueueQuery>(
        PersistedPlayQueueQuery::Restore(prefs->GetInt(keys::LastPlayQueueIndex, -1)));
    const auto revision = this->playQueue.Revision();
    this->playQueue.SelectedLibrary()->EnqueueAndWait(query);
    if (query->GetStatus() != db::IQuery::Finished) {
        return false;
    }

    const auto restored = this->playQueue.RestoreRows(query->Tracks(), revision);
    const int row = query->RestoredIndex();
    if (restored && row >= 0) {
        const auto position = prefs->GetDouble(keys::LastPlayQueueTime, 0.0);
        const auto mode = this->appPrefs->GetBool(keys::ResumePlaybackOnStartup, false)
            ? ITransport::StartMode::Immediate : ITransport::StartMode::Wait;
        auto resume = [this, row, position, mode, revision = *restored] {
            if (this->playQueue.Revision() == revision) {
                PlayAt(
                    row, mode, position,
                    [this] {
                        this->QueueEdited.Publish();
                    },
                    revision);
            }
        };
        const auto library = this->playQueue.SelectedLibrary();
        if (library->GetConnectionState() == LibraryService::ConnectionState::Connected) {
            resume();
        }
        else {
            /* Remote state changes are delivered on the owner dispatcher. An edit invalidates
            the captured revision, and a later Stop, Play or source switch cancels the listener. */
            this->restoreOnConnect = library->ConnectionStateChanged.Subscribe([this, resume](auto state) {
                if (state == LibraryService::ConnectionState::Connected) {
                    this->restoreOnConnect.Reset();
                    resume();
                }
            });
        }
    }
    return true;
}

void PlaybackService::SavePlaybackContext() {
    if (!this->appPrefs->GetBool(keys::SaveSessionOnExit, true)) {
        return;
    }
    const auto prefs = Settings::ForComponent(components::Session);
    const bool active = GetPlaybackState() != PlaybackState::Stopped;
    prefs->SetInt(keys::LastPlayQueueIndex, active ? static_cast<int>(this->playQueue.CurrentRow()) : -1);
    /* A stream of unknown duration has no position we can restore. */
    prefs->SetDouble(keys::LastPlayQueueTime, active && GetDuration() > 0.0 ? GetPosition() : 0.0);
    const auto query = std::shared_ptr<PersistedPlayQueueQuery>(PersistedPlayQueueQuery::Save(this->playQueue.Ids()));
    this->playQueue.SelectedLibrary()->EnqueueAndWait(query);
}

void PlaybackService::Shutdown() {
    if (this->stopped) {
        return;
    }
    this->restoreOnConnect.Reset();
    this->queueChanges.Reset();
    this->stopped = true;
    this->playQueue.Shutdown();

    this->transportConnections = {};
    this->apiEvents->Close();
    SavePlaybackContext();
    this->messageQueue.Unregister(this);
    saveSettings(*this, *this->playbackPrefs);
    this->lastFm.Stop();
    /* the session already has the listener's volume and resume position.
    lower the live output before closing it, including audio already queued. */
    using namespace std::chrono_literals;
    const double volume = this->transport->Volume();
    if (volume > 0 && !this->transport->IsMuted() && this->GetPlaybackState() == PlaybackState::Playing) {
        constexpr auto duration = 750ms;
        const auto end = std::chrono::steady_clock::now() + duration;
        auto now = std::chrono::steady_clock::now();
        while (now < end && this->GetPlaybackState() == PlaybackState::Playing) {
            std::this_thread::sleep_until(std::min(end, now + 10ms));
            now = std::chrono::steady_clock::now();
            const auto remaining = std::max(0.0, std::chrono::duration<double>(end - now).count() /
                std::chrono::duration<double>(duration).count());
            this->transport->SetVolume(volume * remaining * remaining);
        }
    }
    this->transport->Destroy();
}

void PlaybackService::Stop() {
    this->restoreOnConnect.Reset();
    this->playQueue.CancelTrackLookup();
    this->playQueue.CancelNextRow();
    this->transport->Stop();
}

void PlaybackService::PrepareTrack(size_t index) {
    this->playQueue.ResolveTrack(index, GetPlaying(), [this, index](const api::TrackView& track) {
        if (!this->playQueue.IsPreparedRow(index)) {
            return;
        }
        this->transport->PrepareNextTrack(UriForTrack(track), GainForTrack(track));
    });
}

void PlaybackService::SelectLibrary(LibraryService::Shared library) {
    auto previous = this->playQueue.SelectedLibrary();
    if (previous == library) {
        return;
    }

    /* Stop old stream work before resetting the queue's track identifiers. */
    this->Stop();
    for (const auto type : { MESSAGE_STREAM_EVENT, MESSAGE_PREPARE_NEXT_TRACK, MESSAGE_NEXT_TRACK_EDITED, MESSAGE_SEEK,
             MESSAGE_MARK_TRACK_PLAYED, MESSAGE_MARK_TRACK_PLAYING })
    {
        this->messageQueue.Remove(this, type);
    }

    bool hadPlayingTrack;
    {
        std::lock_guard lock(this->playingTrackMutex);
        this->playingTrackLibrary.reset();
        hadPlayingTrack = bool(this->playingTrack);
        this->playingTrack.reset();
        this->seekPosition = -1.0;
    }

    this->playQueue.SelectLibrary(std::move(library));
    if (hadPlayingTrack) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_TRACK);
    }
    POST(this, MESSAGE_NOTIFY_RESET, 0, 0);
}

void PlaybackService::PrepareNextTrack() {
    const auto target = this->playQueue.PrepareNextRow(this->repeatMode);
    if (!target) {
        return;
    }
    if (*target == PlaybackQueue::NoPosition) {
        this->transport->PrepareNextTrack("", ITransport::Gain());
    }
    else {
        PrepareTrack(*target);
    }
}

void PlaybackService::SetRepeatMode(RepeatMode mode) {
    if (this->repeatMode != mode) {
        this->repeatMode = mode;
        POST(this, MESSAGE_PREPARE_NEXT_TRACK, PlaybackQueue::NoPosition, 0);
        POST(this, MESSAGE_MODE_CHANGED, 0, 0);
    }
}

TimeChangeMode PlaybackService::GetTimeChangeMode() noexcept {
    return this->timeChangeMode;
}

void PlaybackService::SetTimeChangeMode(TimeChangeMode mode) noexcept {
    this->timeChangeMode = mode;
}

void PlaybackService::ProcessMessage(IMessage& message) {
    const int type = message.Type();
    if (type == MESSAGE_LOAD_PLAYBACK_CONTEXT) {
        if (!Initialize()) {
            musik::debug::warning("PlaybackService", "Could not restore the saved playback queue");
        }
    }
    else if (type == MESSAGE_MARK_TRACK_PLAYED) {
        if (this->playingTrack) {
            this->lastFm.Scrobble(*this->playingTrack);
        }
        this->MarkTrackAsPlayed(message.UserData1()); /* UserData1 is a trackId */
    }
    else if (type == MESSAGE_MARK_TRACK_PLAYING) {
        if (this->playingTrack) {
            this->lastFm.UpdateNowPlaying(*this->playingTrack);
        }
    }
    else if (type == MESSAGE_STREAM_EVENT) {
        StreamMessage* streamMessage = dynamic_cast<StreamMessage*>(&message);
        const StreamState eventType = static_cast<StreamState>(streamMessage->GetEventType());

        if (eventType == StreamState::Buffering || eventType == StreamState::Buffered ||
            eventType == StreamState::Playing)
        {
            if (streamMessage->GetUri() != this->transport->Uri()) {
                return;
            }
            const auto playing = this->playQueue.ConfirmStream(streamMessage->GetUri(), GetPlaying());
            if (!playing) {
                return;
            }
            OnTrackChanged(playing->row, playing->track);

            if (eventType == StreamState::Playing) {
                this->PrepareNextTrack();
            }
        }

        if (UriAtIndex(this->playQueue.CurrentRow()) == streamMessage->GetUri()) {
            const auto stream = this->transport->GetStreamState();
            if (this->transport->GetPlaybackState() == PlaybackState::Stopped &&
                (stream == StreamState::Destroyed || stream == StreamState::Stopped ||
                    stream == StreamState::OpenFailed))
            {
                /* Canceling startup can end the stream without a playback-state change. */
                this->OnTrackChanged(PlaybackQueue::NoPosition, {});
            }

            this->apiEvents->Notify(MC_PLAYBACK_CHANGED_STREAM);
        }
    }
    else if (type == MESSAGE_PLAYBACK_EVENT) {
        const PlaybackState eventType = static_cast<PlaybackState>(message.UserData1());

        if (eventType == PlaybackState::Stopped) {
            this->OnTrackChanged(PlaybackQueue::NoPosition, std::nullopt);
        }
        else if (eventType == PlaybackState::Prepared) {
            /* notify track change as soon as we're prepared. if we wait until
            we start playing, it may be a while until the UI knows to redraw! */
            const auto row = this->playQueue.CurrentRow();
            auto track = GetTrack(row);
            if (track && UriForTrack(*track) == this->transport->Uri()) {
                OnTrackChanged(row, track);
            }
        }

        this->PlaybackStateChanged.Publish(static_cast<PlaybackState>(eventType));
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_STATE);
    }
    else if (type == MESSAGE_NEXT_TRACK_EDITED) {
        if (this->transport->GetPlaybackState() != PlaybackState::Stopped) {
            /* the user may be moving things around aggressively; we wait a few seconds
            before actually scheduling the next track lookup to avoid a bunch of unnecessary
            I/O (note: the I/O may be over the network in some cases) */
            this->messageQueue.Debounce(
                Message::Create(this, MESSAGE_PREPARE_NEXT_TRACK, PlaybackQueue::NoPosition), 2500);
        }
    }
    else if (type == MESSAGE_PREPARE_NEXT_TRACK) {
        if (this->transport->GetPlaybackState() != PlaybackState::Stopped) {
            this->PrepareNextTrack();
        }
    }
    else if (type == MESSAGE_VOLUME_CHANGED) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_VOLUME);
    }
    else if (type == MESSAGE_MODE_CHANGED) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_MODE);
    }
    else if (type == MESSAGE_SHUFFLED) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_MODE);
    }
    else if (type == MESSAGE_TIME_CHANGED) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_POSITION);
    }
    else if (type == MESSAGE_NOTIFY_EDITED || type == MESSAGE_NOTIFY_RESET) {
        this->QueueEdited.Publish();
    }
    else if (type == MESSAGE_SEEK) {
        if (this->seekPosition != -1.0f) {
            this->transport->SetPosition(this->seekPosition + 0.5f);
            this->seekPosition = -1.0f;
        }
    }
    else if (type == MESSAGE_RELOAD_OUTPUT) {
        /* read stream first: startup may publish Playing between these calls,
        and either observation must retain the pending playback intent. */
        const auto stream = this->transport->GetStreamState();
        const auto state = this->GetPlaybackState();
        const auto index = this->playQueue.CurrentRow();
        const double time = this->GetPosition();
        /* startup can still report Stopped while its stream buffers. preserve
        the requested mode so reloading cannot cancel Play or autoplay Prepare. */
        const bool pendingStart =
            state == PlaybackState::Stopped && (stream == StreamState::Buffering || stream == StreamState::Buffered);
        auto startMode = this->requestedStartMode;
        if (!pendingStart) {
            startMode = (state == PlaybackState::Paused || state == PlaybackState::Prepared)
                ? ITransport::StartMode::Wait
                : ITransport::StartMode::Immediate;
        }

        /* we generally have a MasterTransport available, but apps may
        choose to implement their own transport and use it instead, so
        do this nasty check first... */
        MasterTransport* masterTransport = dynamic_cast<MasterTransport*>(this->transport.get());

        if (masterTransport) {
            const TransportType transportType = static_cast<TransportType>(
                this->playbackPrefs->GetInt(keys::Transport, static_cast<int>(TransportType::Gapless)));

            if (masterTransport->GetType() != transportType) {
                masterTransport->SwitchTo(transportType);
            }
        }

        if (state != PlaybackState::Stopped || pendingStart) {
            this->Stop();
            this->transport->ReloadOutput();

            if (index != PlaybackQueue::NoPosition) {
                this->PlayAt(index, startMode, time, [this, startMode] {
                    if (startMode != ITransport::StartMode::Wait) {
                        return;
                    }
                    const auto result = this->transport->Pause();
                    if (result != MC_OK) {
                        /* the old session was paused. if its replacement cannot
                        pause, stop it before it can start playing unexpectedly. */
                        musik::debug::warning(
                            "PlaybackService", "could not restore paused output: " + std::to_string(result));
                        this->Stop();
                    }
                });
            }
        }
        else {
            this->transport->ReloadOutput();
        }
    }
}

void PlaybackService::OnTrackChanged(size_t pos, std::optional<api::TrackView> track) {
    const auto trackLibrary = track ? this->playQueue.TrackLibrary() : nullptr;
    bool changed;
    {
        std::lock_guard lock(this->playingTrackMutex);
        /* keep the playing track tied to its library across queue edits and library switches. */
        changed = this->playingTrack.has_value() != track.has_value() ||
            (track && this->playingTrack && !track->SameSnapshot(*this->playingTrack));
        if (changed) {
            this->playingTrackLibrary = trackLibrary;
            this->playingTrack = track;
        }
    }
    this->TrackChanged.Publish(pos, track);
    if (changed) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_TRACK);
    }
    this->messageQueue.Remove(this, MESSAGE_MARK_TRACK_PLAYED);
    this->messageQueue.Remove(this, MESSAGE_MARK_TRACK_PLAYING);

    if (track && this->transport->GetStreamState() == StreamState::Playing) {
        /* we consider a track to be played if (1) it enters the playing state and
        it's less than 10 seconds long, or (2) it enters the playing state, and
        remains playing for > 25% of its duration seconds */
        const double duration = this->transport->GetDuration();
        if (duration > 0 && duration < 10.0) {
            this->lastFm.Scrobble(*track);
            this->lastFm.UpdateNowPlaying(*track);
            this->MarkTrackAsPlayed(track->Id());
        }
        else {
            const int64_t delay = std::min((int64_t) (duration * 0.25f) * 1000LL, 20000LL);
            POST_DELAYED(this, MESSAGE_MARK_TRACK_PLAYED, track->Id(), 0, delay);
            POST_DELAYED(this, MESSAGE_MARK_TRACK_PLAYING, track->Id(), 0, 2500LL);
        }
    }
}

void PlaybackService::MarkTrackAsPlayed(int64_t trackId) {
    if (!this->playQueue.TrackLibraryAvailable()) {
        return;
    }
    this->playQueue.SelectedLibrary()->Enqueue(std::make_shared<MarkTrackPlayedQuery>(trackId));
}

bool PlaybackService::Next() {
    if (this->transport->GetPlaybackState() == PlaybackState::Stopped) {
        return false;
    }

    const auto revision = this->playQueue.Revision();
    const auto target = this->playQueue.NextRow(this->repeatMode);
    if (target == PlaybackQueue::NoPosition) {
        return false;
    }
    Play(target, revision);
    return true;
}

bool PlaybackService::Previous() {
    if (this->transport->GetPlaybackState() == PlaybackState::Stopped) {
        return false;
    }
    const auto revision = this->playQueue.Revision();
    const bool restart = this->transport->Position() > PREVIOUS_GRACE_PERIOD;
    const auto target = restart ? this->playQueue.CurrentRow() : this->playQueue.PreviousRow(this->repeatMode);
    if (target >= this->playQueue.Count()) {
        return false;
    }
    Play(target, revision);
    return true;
}

void PlaybackService::ToggleRepeatMode() {
    const RepeatMode mode = GetRepeatMode();
    switch (mode) {
        case RepeatMode::None:
            SetRepeatMode(RepeatMode::List);
            break;
        case RepeatMode::List:
            SetRepeatMode(RepeatMode::Track);
            break;
        default:
            SetRepeatMode(RepeatMode::None);
            break;
    }
}

PlaybackState PlaybackService::GetPlaybackState() {
    return this->transport->GetPlaybackState();
}

void PlaybackService::ReloadOutput() {
    this->messageQueue.Debounce(Message::Create(this, MESSAGE_RELOAD_OUTPUT), 500);
}

void PlaybackService::PlayAt(size_t index, ITransport::StartMode mode, double position, std::function<void()> started,
    std::optional<uint64_t> expectedRevision) {
    this->restoreOnConnect.Reset();
    const auto revision = expectedRevision ? *expectedRevision : this->playQueue.Revision();
    this->playQueue.ResolveTrack(
        index, GetPlaying(),
        [this, index, revision, mode, position, started = std::move(started)](const api::TrackView& track) {
            if (!this->playQueue.StartRow(index, revision,
                    [&](LibraryService& library) {
                        const auto uri =
                            library.GetResourceLocator().GetTrackUri(track.Id(), std::string(track.Filename()));
                        if (uri.empty()) {
                            return false;
                        }
                        this->requestedStartMode = mode;
                        this->transport->Start(uri, GainForTrack(track), mode);
                        if (position > 0.0) {
                            this->transport->SetPosition(position);
                        }
                        return true;
                    }))
            {
                return;
            }
            if (started) {
                started();
            }
        },
        [this] {
            /* Silence the old stream while retaining its endpoint during lookup. */
            this->playQueue.CancelNextRow();
            this->transport->StopForReplacement();
            for (const auto type : { MESSAGE_PREPARE_NEXT_TRACK, MESSAGE_NEXT_TRACK_EDITED, MESSAGE_SEEK }) {
                this->messageQueue.Remove(this, type);
            }
            this->seekPosition = -1.0;
        },
        revision);
}

void PlaybackService::Play(size_t index, std::optional<uint64_t> expectedRevision) {
    this->PlayAt(index, ITransport::StartMode::Immediate, 0, {}, expectedRevision);
}

void PlaybackService::Prepare(size_t index, double position) {
    this->PlayAt(index, ITransport::StartMode::Wait, position);
}

double PlaybackService::GetVolume() {
    return this->transport->Volume();
}

mc_result PlaybackService::Pause() {
    if (this->transport->GetPlaybackState() == PlaybackState::Playing) {
        return this->transport->Pause();
    }
    return MC_OK;
}

mc_result PlaybackService::Resume() {
    const auto state = this->transport->GetPlaybackState();
    if (state == PlaybackState::Paused || state == PlaybackState::Prepared) {
        return this->transport->Resume();
    }
    return MC_OK;
}

mc_result PlaybackService::PauseOrResume() {
    return this->transport->GetPlaybackState() == PlaybackState::Playing ? Pause() : Resume();
}

bool PlaybackService::IsMuted() {
    return this->transport->IsMuted();
}

void PlaybackService::ToggleMute() {
    this->transport->SetMuted(!this->transport->IsMuted());
}

void PlaybackService::SetVolume(double vol) {
    this->transport->SetVolume(vol);
}

double PlaybackService::GetPosition() {
    if (this->timeChangeMode == TimeChangeMode::Seek && this->seekPosition != -1.0f) {
        return this->seekPosition;
    }

    return this->transport->Position();
}

void PlaybackService::SetPosition(double seconds) {
    if (this->timeChangeMode == TimeChangeMode::Seek) {
        seconds = std::max(seconds, (double) 0.0);
        this->seekPosition = seconds;

        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_POSITION);
        this->messageQueue.Debounce(Message::Create(this, MESSAGE_SEEK), 500);
    }
    else { /* TimeChangeMode::Scrub */
        this->transport->SetPosition(seconds);
    }
}

double PlaybackService::GetDuration() {
    const double duration = this->transport->GetDuration();

    if (duration > 0) {
        return duration;
    }

    auto track = GetTrack(this->playQueue.CurrentRow());
    if (!track) {
        track = GetPlaying();
    }

    if (track) {
        if (const auto stored = track->Duration()) {
            return stored->count();
        }
    }
    return 0.0;
}

std::optional<api::TrackView> PlaybackService::GetPlaying() {
    std::lock_guard lock(this->playingTrackMutex);
    return this->playingTrack;
}

std::optional<api::TrackView> PlaybackService::GetTrack(size_t index) {
    const auto revision = this->playQueue.Revision();
    return this->playQueue.FindTrack(index, GetPlaying(), revision);
}

void PlaybackService::OnStreamEvent(StreamState eventType, std::string uri) {
    POST_STREAM_MESSAGE(this, (int64_t) eventType, uri);
}

void PlaybackService::OnPlaybackEvent(PlaybackState eventType) {
    POST(this, MESSAGE_PLAYBACK_EVENT, (int64_t) eventType, 0);
}

void PlaybackService::OnVolumeChanged() {
    POST(this, MESSAGE_VOLUME_CHANGED, 0, 0);
}

void PlaybackService::OnTimeChanged(double time) {
    POST(this, MESSAGE_TIME_CHANGED, 0, 0);
}

std::string PlaybackService::UriAtIndex(size_t index) {
    auto track = GetTrack(index);
    return track ? UriForTrack(*track) : "";
}

std::string PlaybackService::UriForTrack(const api::TrackView& track) {
    return this->playQueue.SelectedLibrary()->GetResourceLocator().GetTrackUri(track.Id(), std::string(track.Filename()));
}

ITransport::Gain PlaybackService::GainForTrack(const api::TrackView& track) {
    ITransport::Gain result;
    const auto settings = ReadGainSettings(*this->playbackPrefs);

    const float preampDb = static_cast<float>(settings.preamp_db);

    result.preamp = powf(10.0f, (preampDb / 20.0f));
    result.peakValid = false;

    if (settings.replay_gain != MC_REPLAY_GAIN_DISABLED) {
        const auto rg = track.ReplayGain().value_or(mc_replay_gain_values MC_REPLAY_GAIN_VALUES_DEFAULT);
        const bool album = settings.replay_gain == MC_REPLAY_GAIN_ALBUM;
        const auto gain = album ? rg.album_gain : rg.track_gain;
        const auto peak = album ? rg.album_peak : rg.track_peak;
        if (gain.present) {
            result.gain = powf(10.0f, gain.value / 20.0f);
        }
        if (peak.present && peak.value > 0.0f) {
            result.peak = 1.0f / peak.value;
            result.peakValid = true;
        }
    }

    return result;
}

mc_result PlaybackService::PlayOrderedIds(
    const library::LibraryView::Shared& trackLibrary, std::span<const int64_t> ids, size_t row) {
    uint64_t revision;
    const auto status = this->playQueue.ReplaceForPlayback(ids, trackLibrary, revision);
    if (status != MC_OK) {
        return status;
    }
    if (row < ids.size()) {
        PlayAt(row, ITransport::StartMode::Immediate, 0, {}, revision);
    }
    this->messageQueue.Post(Message::Create(this, MESSAGE_NOTIFY_RESET));
    return MC_OK;
}

void PlaybackService::InvalidateDisconnectedLibrary() {
    const auto library = this->playQueue.SelectedLibrary();
    bool staleTrack;
    {
        std::lock_guard lock(this->playingTrackMutex);
        staleTrack = this->playingTrackLibrary && !this->playingTrackLibrary->Matches(library.get());
    }
    if (!staleTrack && this->playQueue.TrackLibraryAvailable()) {
        return;
    }
    /* Reconnecting does not make a prior connection's queue IDs valid. */
    this->playQueue.Clear();
    Stop();
    /* A terminal stream event can be filtered once its library is disconnected. */
    this->OnTrackChanged(PlaybackQueue::NoPosition, {});
}

std::optional<api::TrackView> PlaybackService::GetActiveTrack(library::LibraryView::Shared* trackLibrary) {
    const auto stream = this->transport->GetStreamState();
    if (stream != StreamState::Buffering && stream != StreamState::Buffered &&
        GetPlaybackState() == PlaybackState::Stopped)
    {
        return {};
    }

    const auto library = this->playQueue.SelectedLibrary();
    std::lock_guard lock(this->playingTrackMutex);
    if (!this->playingTrack || !this->playingTrackLibrary || !this->playingTrackLibrary->Matches(library.get())) {
        return {};
    }
    if (trackLibrary) {
        *trackLibrary = this->playingTrackLibrary;
    }
    return this->playingTrack;
}
