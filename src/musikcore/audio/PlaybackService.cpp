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

#include <musikcore/playback.h>
#include <musikcore/debug.h>
#include <musikcore/api-impl/common/error.h>
#include <musikcore/audio/MasterTransport.h>
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/MarkTrackPlayedQuery.h>
#include <musikcore/library/query/TrackMetadataQuery.h>
#include <common/runtime/MessageQueue.h>
#include <common/runtime/Message.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Playback.h>
#include <cstdlib>
#include <random>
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
using Editor = PlaybackService::Editor;

#define NO_POSITION (size_t) -1
#define START_OVER (size_t) -2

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

/* internally PlaybackService leverages a message queue for synchronization;
tracks are a special in that they are heavy-weight so aggressively exjected
from caches... sometimes we may have to query for them. if they take more than
the specified timeout we consider it a failure and stop playback. */
#define TRACK_TIMEOUT_MS()                                                                                             \
    static_cast<size_t>(std::max<int64_t>(1, this->appPrefs->GetInt(keys::PlaybackTrackQueryTimeoutMs, 30000)))

PlaybackService::PlaybackService(
    IMessageQueue& messageQueue, LibraryService::Shared library, std::shared_ptr<ITransport> transport)
: playbackPrefs(Settings::ForComponent(components::Playback))
, appPrefs(Settings::ForComponent(components::Settings))
, library(library)
, transport(transport)
, index(NO_POSITION)
, nextIndex(NO_POSITION)
, repeatMode(RepeatMode::None)
, timeChangeMode(TimeChangeMode::Seek)
, seekPosition(-1.0f)
, messageQueue(messageQueue) {
    this->apiEvents = CreatePlaybackEvents();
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
    if (auto* indexer = library->Indexer()) {
        this->indexFinished = indexer->Finished.Subscribe([this](int updates) {
            this->OnIndexerFinished(updates);
        });
        /* cancelled scans can still commit metadata updates before stopping. */
        this->indexCancelled = indexer->Cancelled.Subscribe([this](int updates) {
            this->OnIndexerFinished(updates);
        });
    }
    messageQueue.Register(this);
    messageQueue.Post(Message::Create(this, MESSAGE_LOAD_PLAYBACK_CONTEXT));
}

PlaybackService::PlaybackService(IMessageQueue& messageQueue, LibraryService::Shared library)
: PlaybackService(messageQueue, library, std::make_shared<MasterTransport>()) {
    messageQueue.Register(this);
}

std::optional<api::TrackView> PlaybackService::FindMetadata(int64_t id) {
    const auto found = std::find_if(recentMetadata.begin(), recentMetadata.end(), [id](const auto& track) {
        return track.Id() == id;
    });
    if (found == recentMetadata.end()) {
        return {};
    }
    recentMetadata.splice(recentMetadata.begin(), recentMetadata, found);
    return recentMetadata.front();
}

void PlaybackService::RememberMetadata(api::TrackView track) {
    constexpr size_t capacity = 50;
    recentMetadata.push_front(std::move(track));
    if (recentMetadata.size() > capacity) {
        recentMetadata.pop_back();
    }
}

std::optional<api::TrackView> PlaybackService::ReadMetadata(int64_t id, size_t timeoutMs) {
    auto query = std::make_shared<TrackMetadataQuery>(id);
    library->EnqueueAndWait(query, timeoutMs);
    auto track = query->GetStatus() == db::IQuery::Finished ? query->Result() : std::nullopt;
    if (track && track->Id() == id) {
        RememberMetadata(*track);
        return track;
    }
    return {};
}

void PlaybackService::ClearMetadata() {
    pendingMetadata.reset();
    recentMetadata.clear();
}

PlaybackService::~PlaybackService() {
    this->Shutdown();
}

void PlaybackService::Initialize(bool synchronousRestore) {
    this->messageQueue.Remove(this, MESSAGE_LOAD_PLAYBACK_CONTEXT);
    loadSettings(*this->transport, *this, *playbackPrefs);
    /* remote work needs the host dispatcher; never wait on an unconnected catalog. */
    playback::LoadPlaybackContext(
        library, *this, synchronousRestore && this->library->GetType() == LibraryService::Type::Local);
}

void PlaybackService::Shutdown() {
    if (this->stopped) {
        return;
    }
    this->stopped = true;
    this->CancelMetadataLoad();

    this->transportConnections = {};
    this->indexFinished.Reset();
    this->indexCancelled.Reset();
    this->ClosePlaybackHandles();
    playback::SavePlaybackContext(library, *this);
    this->messageQueue.Unregister(this);
    saveSettings(*this, *playbackPrefs);
    this->lastFm.Stop();
    this->transport->Destroy();
}

void PlaybackService::CancelMetadataLoad() {
    std::lock_guard lock(this->playlistMutex);
    this->pendingMetadata.reset();
    this->messageQueue.Remove(this, MESSAGE_METADATA_TIMEOUT);
}

void PlaybackService::Stop() {
    std::lock_guard lock(this->playlistMutex);
    this->CancelMetadataLoad();
    this->nextIndex = NO_POSITION;
    this->transport->Stop();
}

void PlaybackService::LoadPlaybackMetadata(size_t index, std::function<void()> ready) {
    std::lock_guard lock(this->playlistMutex);
    this->CancelMetadataLoad();
    if (this->TrackAtIndexWithTimeout(index)) {
        ready();
        return;
    }
    if (index >= this->playlist.size() || this->library->GetType() == LibraryService::Type::Local) {
        return;
    }

    const auto revision = this->queueRevision;
    const auto id = this->playlist[index];
    this->messageQueue.Post(Message::Create(this, MESSAGE_METADATA_TIMEOUT), TRACK_TIMEOUT_MS());
    pendingMetadata = std::make_shared<std::function<void()>>(std::move(ready));
    std::weak_ptr<std::function<void()>> pending = pendingMetadata;
    auto query = std::make_shared<TrackMetadataQuery>(id);
    if (library->Enqueue(query,
            [this, index, id, revision, pending](LibraryService::QueryPtr completed) {
                /* owner-thread delivery can outlive a stopped or destroyed playback session. */
                const auto resume = pending.lock();
                if (!resume) {
                    return;
                }
                std::lock_guard lock(playlistMutex);
                if (pendingMetadata != resume) {
                    return;
                }
                CancelMetadataLoad();
                if (stopped || revision != queueRevision || index >= playlist.size() || playlist[index] != id ||
                    (queueOrigin && !MatchesOrigin(*queueOrigin)))
                {
                    return;
                }
                const auto query = std::static_pointer_cast<TrackMetadataQuery>(completed);
                const auto track = query->GetStatus() == db::IQuery::Finished ? query->Result() : std::nullopt;
                if (track && track->Id() == id) {
                    RememberMetadata(*track);
                    (*resume)();
                }
                else {
                    musik::debug::warning("PlaybackService", "could not load remote playback metadata");
                }
            }) < 0)
    {
        CancelMetadataLoad();
        musik::debug::warning("PlaybackService", "could not submit remote playback metadata request");
    }
}

void PlaybackService::PrepareTrack(size_t index) {
    this->LoadPlaybackMetadata(index, [this, index] {
        this->transport->PrepareNextTrack(this->UriAtIndex(index), this->GainAtIndex(index));
    });
}

void PlaybackService::SelectLibrary(LibraryService::Shared library) {
    auto previous = this->library;
    if (previous == library) {
        return;
    }

    /* Stop old stream work before resetting the queue's track identifiers. */
    this->Stop();
    this->indexFinished.Reset();
    this->indexCancelled.Reset();
    for (const auto type : { MESSAGE_STREAM_EVENT, MESSAGE_PREPARE_NEXT_TRACK, MESSAGE_NEXT_TRACK_EDITED, MESSAGE_SEEK,
             MESSAGE_MARK_TRACK_PLAYED, MESSAGE_MARK_TRACK_PLAYING })
    {
        this->messageQueue.Remove(this, type);
    }

    bool hadPlayingTrack;
    {
        std::lock_guard lock(this->playlistMutex);
        this->playlist.clear();
        this->ClearMetadata();
        this->unshuffled.clear();
        this->queueOrigin.reset();
        this->playingOrigin.reset();
        hadPlayingTrack = bool(this->playingTrack);
        this->playingTrack.reset();
        this->index = this->nextIndex = NO_POSITION;
        this->seekPosition = -1.0;
        this->library = std::move(library);
        ++this->queueRevision;
    }

    if (hadPlayingTrack) {
        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_TRACK);
    }
    if (auto* indexer = this->library->Indexer()) {
        this->indexFinished = indexer->Finished.Subscribe([this](int updates) {
            this->OnIndexerFinished(updates);
        });
        /* cancelled scans can still commit metadata updates before stopping. */
        this->indexCancelled = indexer->Cancelled.Subscribe([this](int updates) {
            this->OnIndexerFinished(updates);
        });
    }
    POST(this, MESSAGE_NOTIFY_RESET, 0, 0);
}

void PlaybackService::PrepareNextTrack() {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);

    if (this->Count() > 0) {
        /* repeat track, just keep playing the same thing over and over */
        if (this->repeatMode == RepeatMode::Track) {
            this->nextIndex = this->index;
            this->PrepareTrack(this->index);
        }
        else {
            /* annoying and confusing special case -- the user edited the
            playlist and deleted the currently playing item. let's start
            again from the top... */
            if (this->index == START_OVER) {
                if (!this->playlist.empty()) {
                    this->index = NO_POSITION;
                    this->nextIndex = 0;
                    this->PrepareTrack(nextIndex);
                }
            }
            /* normal case, just move forward */
            else if (this->playlist.size() > this->index + 1) {
                if (this->nextIndex != this->index + 1) {
                    this->nextIndex = this->index + 1;
                    this->PrepareTrack(nextIndex);
                }
            }
            /* repeat list case, wrap around to the beginning if necessary */
            else if (this->repeatMode == RepeatMode::List) {
                if (this->nextIndex != 0) {
                    this->nextIndex = 0;
                    this->PrepareTrack(nextIndex);
                }
            }
            else {
                /* nothing to prepare if we get here. */
                this->transport->PrepareNextTrack("", ITransport::Gain());
            }
        }
    }
}

void PlaybackService::SetRepeatMode(RepeatMode mode) {
    if (this->repeatMode != mode) {
        this->repeatMode = mode;
        POST(this, MESSAGE_PREPARE_NEXT_TRACK, NO_POSITION, 0);
        POST(this, MESSAGE_MODE_CHANGED, 0, 0);
    }
}

TimeChangeMode PlaybackService::GetTimeChangeMode() noexcept {
    return this->timeChangeMode;
}

void PlaybackService::SetTimeChangeMode(TimeChangeMode mode) noexcept {
    this->timeChangeMode = mode;
}

void PlaybackService::ToggleShuffle() {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);

    /* remember the ID of the playing track -- we're going to need to look
    it up after the shuffle */
    int64_t id = -1;
    if (this->index < this->playlist.size()) {
        id = this->playlist[this->index];
    }

    this->ClearMetadata();
    bool shuffled = false;

    if (!this->unshuffled.empty()) { /* shuffled -> unshuffled */
        this->playlist.clear();
        this->playlist.swap(this->unshuffled);
    }
    else { /* unshuffled -> shuffle */
        this->unshuffled = this->playlist;
        std::mt19937 random(std::random_device {}());
        std::shuffle(this->playlist.begin(), this->playlist.end(), random);
        shuffled = true;
    }
    ++this->queueRevision;

    /* find the new playback index and prefetch the next track */
    if (id != -1) {
        const auto found = std::find(playlist.begin(), playlist.end(), id);
        if (found != playlist.end()) {
            this->index = static_cast<size_t>(found - playlist.begin());
            POST(this, MESSAGE_PREPARE_NEXT_TRACK, NO_POSITION, 0);
        }
    }

    POST(this, MESSAGE_SHUFFLED, shuffled ? 1 : 0, 0);
    POST(this, MESSAGE_NOTIFY_EDITED, 0, 0);
}

void PlaybackService::ProcessMessage(IMessage& message) {
    const int type = message.Type();
    if (type == MESSAGE_METADATA_TIMEOUT) {
        this->CancelMetadataLoad();
        musik::debug::warning("PlaybackService", "remote playback metadata request timed out");
    }
    else if (type == MESSAGE_NOTIFY_API_CHANGED) {
        DeliverPlaybackNotification(message);
    }
    else if (type == MESSAGE_LOAD_PLAYBACK_CONTEXT) {
        this->Initialize();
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
            std::optional<api::TrackView> track;

            {
                std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
                if (this->nextIndex != NO_POSITION) {
                    /* in most cases when we get here it means that the next track is
                    starting, so we want to update our internal index. however, because
                    things are asynchronous, this may not always be the case, especially if
                    the tracks are very short, or the user is advancing through songs very
                    quickly. compare the track URIs before we update internal state. */
                    if (this->nextIndex >= this->Count()) {
                        this->nextIndex = NO_POSITION;
                        this->transport->PrepareNextTrack("", ITransport::Gain());
                        return;
                    }

                    if (this->UriAtIndex(this->nextIndex) == streamMessage->GetUri()) {
                        this->index = this->nextIndex;
                        this->nextIndex = NO_POSITION;
                    }
                }

                if (this->index != NO_POSITION) {
                    track = TrackAtIndexWithTimeout(this->index);
                }
            }

            if (track) {
                this->OnTrackChanged(this->index, track);
            }
            else {
                this->Stop();
                return;
            }

            if (eventType == StreamState::Playing) {
                this->PrepareNextTrack();
            }
        }

        bool raiseStreamEvent = false;
        {
            std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
            raiseStreamEvent = this->UriAtIndex(this->index) == streamMessage->GetUri();
        }

        if (raiseStreamEvent) {
            const auto stream = this->transport->GetStreamState();
            if (this->transport->GetPlaybackState() == PlaybackState::Stopped &&
                (stream == StreamState::Destroyed || stream == StreamState::Stopped ||
                    stream == StreamState::OpenFailed))
            {
                /* Canceling startup can end the stream without a playback-state change. */
                this->OnTrackChanged(NO_POSITION, {});
            }

            this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_STREAM);
        }
    }
    else if (type == MESSAGE_PLAYBACK_EVENT) {
        const PlaybackState eventType = static_cast<PlaybackState>(message.UserData1());

        if (eventType == PlaybackState::Stopped) {
            this->OnTrackChanged(NO_POSITION, std::nullopt);
        }
        else if (eventType == PlaybackState::Prepared) {
            /* notify track change as soon as we're prepared. if we wait until
            we start playing, it may be a while until the UI knows to redraw! */
            if (this->UriAtIndex(this->index) == transport->Uri()) {
                auto track = TrackAtIndexWithTimeout(this->index);
                if (track) {
                    this->OnTrackChanged(this->index, track);
                }
                else {
                    this->Stop();
                }
            }
        }

        this->PlaybackStateChanged.Publish(static_cast<PlaybackState>(eventType));
        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_STATE);
    }
    else if (type == MESSAGE_NEXT_TRACK_EDITED) {
        if (transport->GetPlaybackState() != PlaybackState::Stopped) {
            const size_t updatedIndex = static_cast<size_t>(message.UserData1());

            if (updatedIndex != NO_POSITION) {
                this->index = updatedIndex;
                this->nextIndex = NO_POSITION; /* force recalc */
            }

            /* the user may be moving things around aggressively; we wait a few seconds
            before actually scheduling the next track lookup to avoid a bunch of unnecessary
            I/O (note: the I/O may be over the network in some cases) */
            this->messageQueue.Debounce(Message::Create(this, MESSAGE_PREPARE_NEXT_TRACK, updatedIndex), 2500);
        }
    }
    else if (type == MESSAGE_PREPARE_NEXT_TRACK) {
        if (transport->GetPlaybackState() != PlaybackState::Stopped) {
            const size_t updatedIndex = static_cast<size_t>(message.UserData1());

            if (updatedIndex != NO_POSITION) {
                this->index = updatedIndex;
                this->nextIndex = NO_POSITION; /* force recalc */
            }

            this->PrepareNextTrack();
        }
    }
    else if (type == MESSAGE_VOLUME_CHANGED) {
        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_VOLUME);
    }
    else if (type == MESSAGE_MODE_CHANGED) {
        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_MODE);
    }
    else if (type == MESSAGE_SHUFFLED) {
        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_MODE);
    }
    else if (type == MESSAGE_TIME_CHANGED) {
        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_POSITION);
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
        const auto index = this->GetIndex();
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
                playbackPrefs->GetInt(keys::Transport, static_cast<int>(TransportType::Gapless)));

            if (masterTransport->GetType() != transportType) {
                masterTransport->SwitchTo(transportType);
            }
        }

        if (state != PlaybackState::Stopped || pendingStart) {
            this->Stop();
            this->transport->ReloadOutput();

            if (index != NO_POSITION) {
                this->PlayAt(index, startMode);
                if (time > 0.0f) {
                    this->transport->SetPosition(time);
                }

                if (startMode == ITransport::StartMode::Wait) {
                    const auto result = this->transport->Pause();
                    if (result != MC_OK) {
                        /* the old session was paused. if its replacement cannot
                        pause, stop it before it can start playing unexpectedly. */
                        musik::debug::warning(
                            "PlaybackService", "could not restore paused output: " + std::to_string(result));
                        this->Stop();
                    }
                }
            }
        }
        else {
            this->transport->ReloadOutput();
        }
    }
}

void PlaybackService::OnTrackChanged(size_t pos, std::optional<api::TrackView> track) {
    bool changed;
    {
        std::lock_guard lock(this->playlistMutex);
        /* Keep the track's origin across queue edits and legacy backend switches. */
        changed = this->playingTrack.has_value() != track.has_value() ||
            (track && this->playingTrack && !track->SameSnapshot(*this->playingTrack));
        if (changed) {
            this->playingOrigin =
                track ? (this->queueOrigin ? this->queueOrigin : this->CaptureOrigin(this->library->Id())) : nullptr;
            this->playingTrack = track;
        }
    }
    this->TrackChanged.Publish(this->index, track);
    if (changed) {
        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_TRACK);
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
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
    if (this->queueOrigin && !this->MatchesOrigin(*this->queueOrigin)) {
        return;
    }
    this->library->Enqueue(std::make_shared<MarkTrackPlayedQuery>(trackId));
}

bool PlaybackService::Next() {
    if (transport->GetPlaybackState() == PlaybackState::Stopped) {
        return false;
    }

    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);

    if (this->playlist.size() > index + 1) {
        this->Play(index + 1);
        return true;
    }
    else if (this->repeatMode == RepeatMode::List) {
        this->Play(0); /* wrap around */
        return true;
    }

    return false;
}

bool PlaybackService::Previous() {
    if (transport->GetPlaybackState() == PlaybackState::Stopped) {
        return false;
    }

    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);

    if (transport->Position() > PREVIOUS_GRACE_PERIOD) {
        this->Play(index);
        return true;
    }

    if (index > 0) {
        this->Play(index - 1);
        return true;
    }
    else if (this->repeatMode == RepeatMode::List) {
        this->Play(this->Count() - 1); /* wrap around */
        return true;
    }

    return false;
}

bool PlaybackService::IsShuffled() {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
    return !this->unshuffled.empty();
}

size_t PlaybackService::Count() {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
    return this->playlist.size();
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
    return transport->GetPlaybackState();
}

bool PlaybackService::HotSwap(const std::vector<int64_t>& tracks, size_t index) {
    if (&tracks == &playlist) {
        return true;
    }

    if (tracks.empty()) {
        return false;
    }

    bool found = false;
    auto playingTrack = this->GetPlaying();
    if (playingTrack && tracks.size() > index) {
        const auto supplantId = tracks[index];
        const auto playingId = playingTrack->Id();

        /* look at the index hint, see if we can find a matching track without
        iteration. */
        if (supplantId == playingId) {
            found = true;
        }
        /* otherwise search the input */
        else {
            for (size_t i = 0; i < tracks.size(); i++) {
                if (tracks[i] == playingId) {
                    index = i;
                    found = true;
                }
            }
        }
    }

    {
        std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
        this->playlist = tracks;
        this->queueOrigin.reset();
        this->pendingMetadata.reset();
        ++this->queueRevision;
        this->unshuffled.clear();
        this->index = found ? index : NO_POSITION;
        this->nextIndex = NO_POSITION;
    }

    if (found) {
        POST(this, MESSAGE_PREPARE_NEXT_TRACK, this->index, 0);
    }

    POST(this, MESSAGE_NOTIFY_EDITED, NO_POSITION, 0);

    return true;
}

void PlaybackService::Play(const std::vector<int64_t>& tracks, size_t index) {
    {
        std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);

        if (&tracks != &playlist) {
            this->playlist = tracks;
            this->queueOrigin.reset();
            this->pendingMetadata.reset();
            ++this->queueRevision;
            this->unshuffled.clear();
        }
    }

    if (index <= tracks.size()) {
        this->Play(index);
    }

    POST(this, MESSAGE_NOTIFY_RESET, 0, 0);
}

void PlaybackService::ReloadOutput() {
    messageQueue.Debounce(Message::Create(this, MESSAGE_RELOAD_OUTPUT), 500);
}

std::vector<int64_t> PlaybackService::QueueIds() {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
    return this->playlist;
}

void PlaybackService::CopyFrom(const std::vector<int64_t>& source) {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);

    if (&source != &this->playlist) {
        this->queueOrigin.reset();
        this->playlist = source;
        this->ClearMetadata();
        ++this->queueRevision;
    }
    this->index = NO_POSITION;
    this->nextIndex = NO_POSITION;

    if (this->playingTrack) {
        const auto found = std::find(playlist.begin(), playlist.end(), this->playingTrack->Id());
        this->index = found == playlist.end() ? NO_POSITION : static_cast<size_t>(found - playlist.begin());
        POST(this, MESSAGE_PREPARE_NEXT_TRACK, this->index, 0);
    }

    POST(this, MESSAGE_NOTIFY_EDITED, NO_POSITION, 0);
}

void PlaybackService::PlayAt(size_t index, ITransport::StartMode mode) {
    index = std::min(this->Count(), index);

    this->CancelMetadataLoad();
    if (this->library->GetType() == LibraryService::Type::Remote && !this->TrackAtIndexWithTimeout(index)) {
        if (index >= this->Count()) {
            return;
        }
        /* Silence the old stream while retaining its endpoint during lookup. */
        this->nextIndex = NO_POSITION;
        this->transport->StopForReplacement();
        for (const auto type : { MESSAGE_PREPARE_NEXT_TRACK, MESSAGE_NEXT_TRACK_EDITED, MESSAGE_SEEK }) {
            this->messageQueue.Remove(this, type);
        }
        this->seekPosition = -1.0;
        this->LoadPlaybackMetadata(index, [this, index, mode] {
            this->PlayAt(index, mode);
        });
        return;
    }

    std::string uri = this->UriAtIndex(index);
    const auto gain = this->GainAtIndex(index);

    if (uri.size()) {
        this->requestedStartMode = mode;
        transport->Start(uri, gain, mode);
        this->nextIndex = NO_POSITION;
        this->index = index;
    }
}

void PlaybackService::Play(size_t index) {
    this->PlayAt(index, ITransport::StartMode::Immediate);
}

void PlaybackService::Prepare(size_t index, double position) {
    this->PlayAt(index, ITransport::StartMode::Wait);
    if (position > 0.0) {
        this->transport->SetPosition(position);
    }
}

size_t PlaybackService::GetIndex() noexcept {
    return this->index;
}

double PlaybackService::GetVolume() {
    return transport->Volume();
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

void PlaybackService::PauseOrResume() {
    const auto state = transport->GetPlaybackState();
    if (state == PlaybackState::Stopped) {
        if (this->Count()) {
            this->Play(0);
        }
    }
    else {
        const auto result = musik::core::playback::PauseOrResume(*this->transport);
        if (result != MC_OK) {
            musik::debug::warning("PlaybackService", "device playback control failed: " + std::to_string(result));
        }
    }
}

bool PlaybackService::IsMuted() {
    return transport->IsMuted();
}

void PlaybackService::ToggleMute() {
    transport->SetMuted(!transport->IsMuted());
}

void PlaybackService::SetVolume(double vol) {
    transport->SetVolume(vol);
}

double PlaybackService::GetPosition() {
    if (this->timeChangeMode == TimeChangeMode::Seek && this->seekPosition != -1.0f) {
        return this->seekPosition;
    }

    return transport->Position();
}

void PlaybackService::SetPosition(double seconds) {
    if (this->timeChangeMode == TimeChangeMode::Seek) {
        seconds = std::max(seconds, (double) 0.0);
        this->seekPosition = seconds;

        this->NotifyPlaybackChanged(MC_PLAYBACK_CHANGED_POSITION);
        messageQueue.Debounce(Message::Create(this, MESSAGE_SEEK), 500);
    }
    else { /* TimeChangeMode::Scrub */
        transport->SetPosition(seconds);
    }
}

double PlaybackService::GetDuration() {
    std::optional<api::TrackView> track;

    const double duration = this->transport->GetDuration();

    if (duration > 0) {
        return duration;
    }

    {
        std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
        const size_t index = this->index;
        if (index < this->playlist.size()) {
            track = TrackAtIndexWithTimeout(index);
        }
    }

    if (track) {
        if (const auto stored = track->Duration()) {
            return stored->count();
        }
    }
    return 0.0;
}

std::optional<api::TrackView> PlaybackService::GetTrack(size_t index) {
    std::lock_guard lock(this->playlistMutex);
    if (this->library->GetConnectionState() != LibraryService::ConnectionState::Connected ||
        (this->queueOrigin && !this->MatchesOrigin(*this->queueOrigin)) || index >= this->playlist.size())
    {
        return {};
    }
    return this->TrackAtIndexWithTimeout(index);
}

std::optional<api::TrackView> PlaybackService::GetPlaying() {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
    return this->playingTrack;
}

std::optional<api::TrackView> PlaybackService::TrackAtIndexWithTimeout(size_t index) {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
    if (this->library->GetConnectionState() != LibraryService::ConnectionState::Connected) {
        return std::nullopt;
    }

    if (this->queueOrigin && !this->MatchesOrigin(*this->queueOrigin)) {
        return {};
    }

    if (index >= this->playlist.size()) {
        return std::nullopt;
    }

    if (auto cached = this->FindMetadata(this->playlist[index])) {
        return cached;
    }
    if (this->playingTrack && this->playingTrack->Id() == this->playlist[index]) {
        return this->playingTrack;
    }
    /* remote metadata is loaded by LoadPlaybackMetadata(), never by a UI-side getter. */
    return this->library->GetType() == LibraryService::Type::Remote
        ? std::nullopt
        : this->ReadMetadata(this->playlist[index], TRACK_TIMEOUT_MS());
}

Editor PlaybackService::Edit() {
    return Editor(*this, this->playlist, this->messageQueue, this->playlistMutex);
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

void PlaybackService::OnIndexerFinished(int trackCount) {
    std::unique_lock<std::recursive_mutex> lock(this->playlistMutex);
    this->ClearMetadata();
}

/* track the playing position as entries move: duplicate tracks make an ID
lookup insufficient to identify the playing queue entry. */

PlaybackService::Editor::Editor(PlaybackService& playback, std::vector<int64_t>& tracks, Queue& queue, Mutex& mutex)
: playback(playback)
, tracks(tracks)
, queue(queue)
, lock(mutex)
, edited(false) {
    this->playIndex = playback.GetIndex();
    this->nextTrackInvalidated = false;
}

PlaybackService::Editor::Editor(Editor&& other)
: playback(other.playback)
, tracks(other.tracks)
, queue(other.queue)
, playIndex(other.playIndex)
, edited(std::exchange(other.edited, false)) {
    std::swap(this->lock, other.lock);

    /* we may never actually edit the playing track, but instead, edit the
    track that's up next. if that happens, we need to reload the next track.
    we COULD do this unconditionally, but it requires I/O, so it's best to
    avoid if possible. */
    this->nextTrackInvalidated = other.nextTrackInvalidated;
}

PlaybackService::Editor::~Editor() {
    if (this->edited) {
        ++this->playback.queueRevision;
        /* we've been tracking the playback index through edit operations. let's
        update it here. */

        /* make sure the play index we're requesting is in bounds */
        if (this->playIndex != this->playback.GetIndex() || this->nextTrackInvalidated) {
            if (this->playback.Count() > 0 && this->playIndex != NO_POSITION) {
                this->playIndex = std::min(this->playback.Count() - 1, this->playIndex);
            }

            this->queue.Post(Message::Create(&this->playback, MESSAGE_NEXT_TRACK_EDITED, this->playIndex));
        }

        this->playback.messageQueue.Post(Message::Create(&this->playback, MESSAGE_NOTIFY_EDITED, 0, 0));
    }

    /* implicitly unlocks the mutex when this block exists */
}

bool PlaybackService::Editor::Insert(int64_t id, size_t index) {
    this->tracks.insert(this->tracks.begin() + std::min(index, this->tracks.size()), id);
    this->edited = true;
    if (this->playIndex != NO_POSITION && index <= this->playIndex) {
        ++this->playIndex;
    }

    if (index == this->playIndex + 1) {
        this->nextTrackInvalidated = true;
    }

    return true;
}

bool PlaybackService::Editor::Swap(size_t index1, size_t index2) {
    if (index1 < tracks.size() && index2 < tracks.size() && index1 != index2) {
        std::swap(tracks[index1], tracks[index2]);
        this->edited = true;
        if (index1 == this->playIndex) {
            this->playIndex = index2;
            this->nextTrackInvalidated = true;
        }
        else if (index2 == this->playIndex) {
            this->playIndex = index1;
            this->nextTrackInvalidated = true;
        }

        return true;
    }
    return false;
}

bool PlaybackService::Editor::Move(size_t from, size_t to) {
    if (from < tracks.size() && to < tracks.size() && from != to) {
        const auto id = tracks[from];
        tracks.erase(tracks.begin() + from);
        tracks.insert(tracks.begin() + to, id);
        this->edited = true;
        if (from == this->playIndex) {
            this->playIndex = to;
        }
        else if (to == this->playIndex) {
            this->playIndex += (from > to) ? 1 : -1;
        }

        if (to == this->playIndex + 1) {
            this->nextTrackInvalidated = true;
        }

        return true;
    }
    return false;
}

bool PlaybackService::Editor::Delete(size_t index) {
    if (index < tracks.size()) {
        tracks.erase(tracks.begin() + index);
        this->edited = true;
        if (this->playback.Count() == 0) {
            this->playIndex = NO_POSITION;
        }
        if (index == this->playIndex) {
            this->playIndex = START_OVER;
        }
        else if (index == this->playIndex + 1) {
            this->nextTrackInvalidated = true;
        }
        else if (index < this->playIndex) {
            --this->playIndex;
        }
        return true;
    }
    return false;
}

void PlaybackService::Editor::Add(const int64_t id) {
    this->tracks.push_back(id);

    if (this->playback.Count() - 1 == this->playIndex + 1) {
        this->nextTrackInvalidated = true;
    }

    this->edited = true;
}

void PlaybackService::Editor::Clear() {
    playback.ClearMetadata();
    playback.playlist.clear();
    playback.unshuffled.clear();
    playback.queueOrigin.reset();
    this->playIndex = -1;
    this->nextTrackInvalidated = true;
    this->edited = true;
}

void PlaybackService::Editor::Shuffle() {
    /* inefficient -- we can do it faster with a bit more logic. if
    this ever becomes a problem we can speed it up. */
    if (playback.IsShuffled()) {
        playback.ToggleShuffle(); /* off */
    }

    playback.ToggleShuffle(); /* on */
    this->playIndex = playback.GetIndex();
    this->nextTrackInvalidated = true;
    this->edited = true;
}

std::string PlaybackService::UriAtIndex(size_t index) {
    std::lock_guard lock(this->playlistMutex);
    if (index < this->playlist.size()) {
        auto track = TrackAtIndexWithTimeout(index);
        if (track) {
            return this->library->GetResourceLocator().GetTrackUri(track->Id(), std::string(track->Filename()));
        }
    }
    return "";
}

static mc_playback_gain_settings readGainSettings(Settings& prefs) {
    const auto mode = prefs.GetInt(keys::ReplayGainMode, MC_REPLAY_GAIN_DISABLED);
    mc_replay_gain_mode replayGain = MC_REPLAY_GAIN_DISABLED;
    if (mode == MC_REPLAY_GAIN_ALBUM) {
        replayGain = MC_REPLAY_GAIN_ALBUM;
    }
    else if (mode != MC_REPLAY_GAIN_DISABLED) {
        replayGain = MC_REPLAY_GAIN_TRACK;
    }
    return { prefs.GetDouble(keys::PreampDecibels, 0.0), replayGain };
}

mc_result MC_CALL mc_playback_get_gain_settings(mc_playback_gain_settings* settings) {
    if (!settings) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        *settings = readGainSettings(*Settings::ForComponent(components::Playback));
        return MC_OK;
    });
}

mc_result MC_CALL mc_playback_set_preamp(double decibels) {
    if (!std::isfinite(decibels) || decibels < -20.0 || decibels > 20.0) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        const auto prefs = Settings::ForComponent(components::Playback);
        prefs->SetDouble(keys::PreampDecibels, decibels);
        prefs->Save();
        return MC_OK;
    });
}

mc_result MC_CALL mc_playback_set_replay_gain(mc_replay_gain_mode mode) {
    if (mode != MC_REPLAY_GAIN_DISABLED && mode != MC_REPLAY_GAIN_TRACK && mode != MC_REPLAY_GAIN_ALBUM) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        const auto prefs = Settings::ForComponent(components::Playback);
        prefs->SetInt(keys::ReplayGainMode, static_cast<int>(mode));
        prefs->Save();
        return MC_OK;
    });
}

ITransport::Gain PlaybackService::GainAtIndex(size_t index) {
    ITransport::Gain result;
    const auto settings = readGainSettings(*playbackPrefs);

    const float preampDb = static_cast<float>(settings.preamp_db);

    result.preamp = powf(10.0f, (preampDb / 20.0f));
    result.peakValid = false;

    if (settings.replay_gain != MC_REPLAY_GAIN_DISABLED && index < this->playlist.size()) {
        auto track = TrackAtIndexWithTimeout(index);
        if (track) {
            const auto rg = track->ReplayGain().value_or(mc_replay_gain_values MC_REPLAY_GAIN_VALUES_DEFAULT);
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
    }

    return result;
}
