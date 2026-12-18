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

#include "LocalPlaybackService.h"
#include "Outputs.h"
#include <musikcore/api-impl/sdk/playback-events.h>
#include <musikcore/api-impl/sdk/play-queue.h>
#include <musikcore/api-impl/sdk/library-handles.h>

#include <musikcore/playback.h>
#include <musikcore/debug.h>
#include <musikcore/audio/CrossfadeTransport.h>
#include <musikcore/audio/GaplessTransport.h>
#include <musikcore/library/LocalLibraryConstants.h>
#include <musikcore/library/query/MarkTrackPlayedQuery.h>
#include <musikcore/library/query/PersistedPlayQueueQuery.h>
#include <musikcore/message-queue.hpp>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/audio/PlaybackGainSettings.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/support/Common.h>
#include <fstream>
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

class LocalPlaybackService::StreamMessage : public Message {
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

static inline void loadSettings(ITransport& transport, LocalPlaybackService& playback, Settings& prefs) {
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

static inline void saveSettings(LocalPlaybackService& playback, Settings& prefs) {
    prefs.SetDouble(keys::Volume, playback.GetVolume());
    prefs.SetInt(keys::RepeatMode, static_cast<int>(playback.GetRepeatMode()));
    prefs.SetInt(keys::TimeChangeMode, static_cast<int>(playback.GetTimeChangeMode()));
}

LocalPlaybackService::LocalPlaybackService(
    IMessageQueue& messageQueue, LibraryService::Shared library, std::shared_ptr<ITransport> transport)
: apiEvents(std::make_shared<PlaybackEvents>(messageQueue))
, playQueue(this->apiEvents, messageQueue)
, configuredLibrary(library)
, playbackPrefs(Settings::ForComponent(components::Playback))
, appPrefs(Settings::ForComponent(components::Settings))
, transport(std::move(transport))
, repeatMode(RepeatMode::None)
, timeChangeMode(TimeChangeMode::Seek)
, seekPosition(-1.0f)
, messageQueue(messageQueue) {
    using Change = PlaybackQueue::Change;
    this->queueChanges = this->playQueue.Subscribe([this](Change change) {
        switch (change) {
            case Change::EntriesChanged:
                POST(this, MESSAGE_NOTIFY_EDITED, 0, 0);
                break;
            case Change::NextEntryChanged:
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
    if (this->transport) {
        this->BindTransportEvents();
    }
    else {
        this->SelectConfiguredTransport();
    }
    messageQueue.Register(this);
    this->outputReload = outputs::OnReload([this] {
        this->messageQueue.Debounce(Message::Create(this, MESSAGE_RELOAD_OUTPUT), 500);
    });
    messageQueue.Post(Message::Create(this, MESSAGE_LOAD_PLAYBACK_CONTEXT));
}

LocalPlaybackService::LocalPlaybackService(IMessageQueue& messageQueue, LibraryService::Shared library)
: LocalPlaybackService(messageQueue, library, nullptr) {}

LocalPlaybackService::~LocalPlaybackService() {
    this->Shutdown();
}

bool LocalPlaybackService::SelectConfiguredTransport() {
    /* an injected transport stays attached when the output changes. */
    if (this->transport && !this->configuredTransport) {
        return false;
    }

    const auto preference = this->playbackPrefs->GetInt(keys::Transport, static_cast<int>(TransportType::Gapless));
    const auto type = preference == static_cast<int>(TransportType::Crossfade)
        ? TransportType::Crossfade
        : TransportType::Gapless;
    if (this->configuredTransport == type) {
        return false;
    }

    std::shared_ptr<ITransport> replacement;
    if (type == TransportType::Crossfade) {
        replacement = std::make_shared<CrossfadeTransport>();
    }
    else {
        replacement = std::make_shared<GaplessTransport>();
    }

    if (this->transport) {
        const double volume = this->transport->Volume();
        const bool muted = this->transport->IsMuted();
        this->transportConnections = {};
        this->transport->Destroy();
        replacement->SetVolume(volume);
        replacement->SetMuted(muted);
    }
    this->transport = std::move(replacement);
    this->configuredTransport = type;
    this->BindTransportEvents();
    return true;
}

void LocalPlaybackService::BindTransportEvents() {
    this->transportConnections = {
        .stream = this->transport->StreamEvent.Subscribe([this](auto state, std::string uri) {
            this->OnStreamEvent(state, std::move(uri));
        }),
        .playback = this->transport->PlaybackEvent.Subscribe([this](auto state) {
            this->OnPlaybackEvent(state);
        }),
        .volume = this->transport->VolumeChanged.Subscribe([this] {
            this->OnVolumeChanged();
        }),
        .time = this->transport->TimeChanged.Subscribe([this](double time) {
            this->OnTimeChanged(time);
        }),
    };
}

static std::filesystem::path sessionPath() {
    return sdk::fs::pathFromUtf8(GetDataDirectory()) / "playback-session.json";
}

void LocalPlaybackService::Initialize() {
    this->messageQueue.Remove(this, MESSAGE_LOAD_PLAYBACK_CONTEXT);
    loadSettings(*this->transport, *this, *this->playbackPrefs);
    if (!this->appPrefs->GetBool(keys::SaveSessionOnExit, true)) {
        return;
    }

    std::ifstream input(sessionPath(), std::ios::binary);
    if (!input) {
        return;
    }
    const auto session = nlohmann::json::parse(input, nullptr, false);
    if (!session.is_object()) {
        return;
    }
    try {
        SavedSession saved {
            .uuid = session.at("uuid").get<std::string>(),
            .tracks = {},
            .index = PlaybackQueue::NoPosition,
            .position = session.at("position").get<double>(),
            .verifying = {},
        };
        const auto& tracks = session.at("tracks");
        if (!tracks.is_array() || !std::isfinite(saved.position) || saved.position < 0.0) {
            return;
        }
        saved.tracks.reserve(tracks.size());
        for (const auto& id : tracks) {
            if (!id.is_number_integer() || id.get<int64_t>() <= 0) {
                return;
            }
            saved.tracks.push_back(id.get<int64_t>());
        }
        const auto& index = session.at("index");
        if (index.is_number_integer() && index.get<int64_t>() >= 0 && index.get<uint64_t>() < saved.tracks.size()) {
            saved.index = index.get<size_t>();
        }
        this->pendingRestore = std::move(saved);
    }
    catch (const nlohmann::json::exception&) {
        return;
    }
    this->RestoreSession(ffi::CreateLibrary(this->configuredLibrary.lock()));
}

void LocalPlaybackService::ObserveSource(const LibraryService::Shared& source) {
    this->sourceChanged.Reset();
    if (source->GetType() == LibraryService::Type::Remote) {
        /* an explicit session can disconnect after the user leaves its tab. */
        this->sourceChanged = source->ConnectionStateChanged.Subscribe([this](auto) {
            this->messageQueue.Post(Message::Create(this, MESSAGE_SOURCE_CHANGED));
        });
    }
}

void LocalPlaybackService::RestoreSession(const library::Library::Shared& source) {
    if (!this->pendingRestore || this->pendingRestore->verifying || this->playQueue.Count() ||
        !source || source->Uuid().empty() ||
        source->Uuid() != this->pendingRestore->uuid ||
        source->Service()->GetConnectionState() != LibraryService::ConnectionState::Connected)
    {
        return;
    }
    auto& saved = *this->pendingRestore;
    if (source->Kind() == LibraryService::Type::Remote) {
        this->InstallSession(source, saved.tracks, saved.index);
        return;
    }

    /* keep tab selection responsive even when an explicit writer is busy.
    only the configured database must be ready before startup returns. */
    auto query = std::make_shared<PersistedPlayQueueQuery>(saved.tracks, saved.index);
    saved.verifying = source;
    auto verified = [this, query] {
        if (!this->pendingRestore) {
            return;
        }
        auto library = std::move(this->pendingRestore->verifying);
        if (query->GetStatus() != db::IQuery::Finished) {
            musik::debug::warning("LocalPlaybackService", "Could not verify the saved queue");
            return;
        }
        this->InstallSession(library, query->Tracks(), query->RestoredIndex());
    };
    if (source->Service() == this->configuredLibrary.lock()) {
        source->Service()->EnqueueAndWait(query);
        verified();
    }
    else if (!source->Service()->Enqueue(query, [events = this->Events(), verified](auto) {
        if (auto owner = events.lock()) {
            owner->Post(verified);
        }
    })) {
        saved.verifying.reset();
        musik::debug::warning("LocalPlaybackService", "Could not submit saved queue verification");
    }
}

void LocalPlaybackService::InstallSession(
    const library::Library::Shared& source, std::span<const int64_t> ids, size_t index)
{
    this->ObserveSource(source->Service());
    const auto restored = this->playQueue.RestoreEntries(ids, source);
    if (!restored) {
        return;
    }
    if (index >= ids.size()) {
        this->pendingRestore.reset();
        return;
    }

    /* `Start()` can return while still buffering. keep the saved row and
    position until the transport reports that playback is ready. */
    const auto position = this->pendingRestore->position;
    const auto mode = this->appPrefs->GetBool(keys::ResumePlaybackOnStartup, false)
        ? ITransport::StartMode::Immediate
        : ITransport::StartMode::Wait;
    this->PlayAt(index, mode, position, [this] {
        this->QueueEdited.Publish();
    }, *restored);
}

void LocalPlaybackService::SavePlaybackContext() {
    /* the last state notification may still be waiting on the dispatcher. */
    const auto index = this->playQueue.CurrentIndex();
    const bool active = index != PlaybackQueue::NoPosition && this->GetPlaybackState() != PlaybackState::Stopped;
    if ((this->pendingRestore && !active) || !this->appPrefs->GetBool(keys::SaveSessionOnExit, true)) {
        return;
    }

    /* the daemon and its UI both save settings. only playback owns this file. */
    const auto path = sessionPath();
    std::error_code error;
    const auto source = this->playQueue.TrackLibrary();
    if (!source || source->Uuid().empty() || !this->playQueue.Count()) {
        std::filesystem::remove(path, error);
        if (error) {
            musik::debug::warning("LocalPlaybackService", "Could not clear the saved queue");
        }
        return;
    }

    const double position = active && this->GetDuration() > 0.0 ? this->GetPosition() : 0.0;
    const nlohmann::json session {
        { "uuid", source->Uuid() },
        { "tracks", this->playQueue.Ids() },
        { "index", active ? static_cast<int64_t>(index) : -1 },
        { "position", position },
    };
    auto temporary = path;
    temporary += ".tmp";
    std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
    output << session;
    output.close();
    if (output) {
        std::filesystem::rename(temporary, path, error);
    }
    if (!output || error) {
        musik::debug::warning("LocalPlaybackService", "Could not save playback session");
        std::filesystem::remove(temporary, error);
    }
}

void LocalPlaybackService::Shutdown() {
    if (this->stopped) {
        return;
    }

    this->sourceChanged.Reset();
    this->queueChanges.Reset();
    this->outputReload.Reset();
    this->stopped = true;
    this->playQueue.Shutdown();

    this->transportConnections = {};
    this->apiEvents->Close();
    SavePlaybackContext();
    this->messageQueue.Unregister(this);
    saveSettings(*this, *this->playbackPrefs);
    this->lastFm.Stop();
    this->FadeOutOnShutdown();
    this->transport->Destroy();
}

void LocalPlaybackService::FadeOutOnShutdown() {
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
}

void LocalPlaybackService::Stop() {
    this->pendingRestore.reset();
    this->playQueue.CancelTrackLookup();
    this->playQueue.CancelNextEntry();
    this->transport->Stop();
}

void LocalPlaybackService::PrepareTrack(size_t index) {
    this->playQueue.ResolveTrack(index, GetPlaying(), [this, index](const api::Track& track, StateVersion) {
        if (!this->playQueue.IsPreparedIndex(index)) {
            return;
        }
        this->transport->PrepareNextTrack(UriForTrack(track), GainForTrack(track));
    });
}

void LocalPlaybackService::Retire() {
    this->CancelPendingSeek();
}

void LocalPlaybackService::CancelPendingSeek() {
    this->messageQueue.Remove(this, MESSAGE_SEEK);
    this->seekPosition = -1.0;
}

void LocalPlaybackService::ResetPlaybackSource() {
    this->Stop();
    for (const auto type : { MESSAGE_STREAM_EVENT, MESSAGE_PREPARE_NEXT_TRACK, MESSAGE_NEXT_TRACK_EDITED,
             MESSAGE_MARK_TRACK_PLAYED, MESSAGE_MARK_TRACK_PLAYING })
    {
        this->messageQueue.Remove(this, type);
    }

    this->CancelPendingSeek();
    bool hadPlayingTrack;
    {
        std::lock_guard lock(this->playingTrackMutex);
        this->playingTrackLibrary.reset();
        hadPlayingTrack = bool(this->playingTrack);
        this->playingTrack.reset();
    }

    if (hadPlayingTrack) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_TRACK);
    }
    POST(this, MESSAGE_NOTIFY_RESET, 0, 0);
}

void LocalPlaybackService::PrepareNextTrack() {
    const auto target = this->playQueue.PrepareNextEntry(this->repeatMode);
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

void LocalPlaybackService::SetRepeatMode(RepeatMode mode) {
    if (this->repeatMode != mode) {
        this->repeatMode = mode;
        POST(this, MESSAGE_PREPARE_NEXT_TRACK, PlaybackQueue::NoPosition, 0);
        POST(this, MESSAGE_MODE_CHANGED, 0, 0);
    }
}

TimeChangeMode LocalPlaybackService::GetTimeChangeMode() noexcept {
    return this->timeChangeMode;
}

void LocalPlaybackService::SetTimeChangeMode(TimeChangeMode mode) noexcept {
    this->timeChangeMode = mode;
}

void LocalPlaybackService::ProcessMessage(IMessage& message) {
    const int type = message.Type();
    if (type == MESSAGE_LOAD_PLAYBACK_CONTEXT) {
        this->Initialize();
    }
    else if (type == MESSAGE_SOURCE_CHANGED) {
        this->InvalidateDisconnectedLibrary();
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
            OnTrackChanged(playing->index, playing->track);

            if (eventType == StreamState::Playing) {
                this->PrepareNextTrack();
            }
        }

        if (UriAtIndex(this->playQueue.CurrentIndex()) == streamMessage->GetUri()) {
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
        if (eventType != PlaybackState::Stopped && this->playQueue.CurrentIndex() != PlaybackQueue::NoPosition) {
            this->pendingRestore.reset();
        }

        if (eventType == PlaybackState::Stopped) {
            this->OnTrackChanged(PlaybackQueue::NoPosition, std::nullopt);
        }
        else if (eventType == PlaybackState::Prepared) {
            /* notify track change as soon as we're prepared. if we wait until
            we start playing, it may be a while until the UI knows to redraw! */
            const auto index = this->playQueue.CurrentIndex();
            auto track = GetTrack(index);
            if (track && UriForTrack(*track) == this->transport->Uri()) {
                OnTrackChanged(index, track);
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
        const auto index = this->playQueue.CurrentIndex();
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

        const bool switched = this->SelectConfiguredTransport();
        const bool restart = state != PlaybackState::Stopped || pendingStart;
        if (restart) {
            this->Stop();
        }
        if (!switched) {
            this->transport->ReloadOutput();
        }
        if (restart) {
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
                            "LocalPlaybackService", "could not restore paused output: " + std::to_string(result));
                        this->Stop();
                    }
                });
            }
        }
    }
}

void LocalPlaybackService::OnTrackChanged(size_t pos, std::optional<api::Track> track) {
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

void LocalPlaybackService::MarkTrackAsPlayed(int64_t trackId) {
    library::Library::Shared source;
    {
        std::lock_guard lock(this->playingTrackMutex);
        source = this->playingTrackLibrary;
    }
    if (source) {
        source->Enqueue(std::make_shared<MarkTrackPlayedQuery>(trackId));
    }
}

bool LocalPlaybackService::Next() {
    if (this->transport->GetPlaybackState() == PlaybackState::Stopped) {
        return false;
    }

    const auto queueVersion = this->playQueue.QueueVersion();
    const auto target = this->playQueue.NextIndex(this->repeatMode);
    if (target == PlaybackQueue::NoPosition) {
        return false;
    }
    Play(target, queueVersion);
    return true;
}

bool LocalPlaybackService::Previous() {
    if (this->transport->GetPlaybackState() == PlaybackState::Stopped) {
        return false;
    }
    const auto queueVersion = this->playQueue.QueueVersion();
    const bool restart = this->transport->Position() > PREVIOUS_GRACE_PERIOD;
    const auto target = restart ? this->playQueue.CurrentIndex() : this->playQueue.PreviousIndex(this->repeatMode);
    if (target >= this->playQueue.Count()) {
        return false;
    }
    Play(target, queueVersion);
    return true;
}

void LocalPlaybackService::ToggleRepeatMode() {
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

PlaybackState LocalPlaybackService::GetPlaybackState() {
    return this->transport->GetPlaybackState();
}

void LocalPlaybackService::PlayAt(size_t index, ITransport::StartMode mode, double position, std::function<void()> started,
    std::optional<StateVersion> expectedQueueVersion) {
    const auto queueVersion = expectedQueueVersion ? *expectedQueueVersion : this->playQueue.QueueVersion();
    this->playQueue.ResolveTrack(
        index, GetPlaying(),
        [this, index, mode, position, started = std::move(started)](const api::Track& track, StateVersion version) {
            if (!this->playQueue.StartAt(index, version,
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
            this->playQueue.CancelNextEntry();
            this->transport->StopForReplacement();
            for (const auto type : { MESSAGE_PREPARE_NEXT_TRACK, MESSAGE_NEXT_TRACK_EDITED, MESSAGE_SEEK }) {
                this->messageQueue.Remove(this, type);
            }
            this->seekPosition = -1.0;
        },
        queueVersion);
}

void LocalPlaybackService::Play(size_t index, std::optional<StateVersion> expectedQueueVersion) {
    this->pendingRestore.reset();
    this->PlayAt(index, ITransport::StartMode::Immediate, 0, {}, expectedQueueVersion);
}

void LocalPlaybackService::Prepare(size_t index, double position) {
    this->pendingRestore.reset();
    this->PlayAt(index, ITransport::StartMode::Wait, position);
}

double LocalPlaybackService::GetVolume() {
    return this->transport->Volume();
}

mc_result LocalPlaybackService::Pause() {
    if (this->transport->GetPlaybackState() == PlaybackState::Playing) {
        return this->transport->Pause();
    }
    return MC_OK;
}

mc_result LocalPlaybackService::Resume() {
    const auto state = this->transport->GetPlaybackState();
    if (state == PlaybackState::Paused || state == PlaybackState::Prepared) {
        return this->transport->Resume();
    }
    return MC_OK;
}

mc_result LocalPlaybackService::PauseOrResume() {
    return this->transport->GetPlaybackState() == PlaybackState::Playing ? Pause() : Resume();
}

bool LocalPlaybackService::IsMuted() {
    return this->transport->IsMuted();
}

void LocalPlaybackService::ToggleMute() {
    this->transport->SetMuted(!this->transport->IsMuted());
}

mc_result LocalPlaybackService::SetVolume(double vol) {
    this->transport->SetVolume(vol);
    return MC_OK;
}

double LocalPlaybackService::GetPosition() {
    if (this->timeChangeMode == TimeChangeMode::Seek && this->seekPosition != -1.0f) {
        return this->seekPosition;
    }

    return this->transport->Position();
}

mc_result LocalPlaybackService::SetPosition(double seconds) {
    if (this->timeChangeMode == TimeChangeMode::Seek) {
        seconds = std::max(seconds, (double) 0.0);
        this->seekPosition = seconds;

        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_POSITION);
        this->messageQueue.Debounce(Message::Create(this, MESSAGE_SEEK), 500);
    }
    else { /* TimeChangeMode::Scrub */
        this->transport->SetPosition(seconds);
    }
    return MC_OK;
}

double LocalPlaybackService::GetDuration() {
    const double duration = this->transport->GetDuration();

    if (duration > 0) {
        return duration;
    }

    auto track = GetTrack(this->playQueue.CurrentIndex());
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

std::optional<api::Track> LocalPlaybackService::GetPlaying() {
    std::lock_guard lock(this->playingTrackMutex);
    return this->playingTrack;
}

std::optional<api::Track> LocalPlaybackService::GetTrack(size_t index) {
    const auto queueVersion = this->playQueue.QueueVersion();
    return this->playQueue.FindTrack(index, GetPlaying(), queueVersion);
}

void LocalPlaybackService::OnStreamEvent(StreamState eventType, std::string uri) {
    POST_STREAM_MESSAGE(this, (int64_t) eventType, uri);
}

void LocalPlaybackService::OnPlaybackEvent(PlaybackState eventType) {
    POST(this, MESSAGE_PLAYBACK_EVENT, (int64_t) eventType, 0);
}

void LocalPlaybackService::OnVolumeChanged() {
    POST(this, MESSAGE_VOLUME_CHANGED, 0, 0);
}

void LocalPlaybackService::OnTimeChanged(double time) {
    POST(this, MESSAGE_TIME_CHANGED, 0, 0);
}

std::string LocalPlaybackService::UriAtIndex(size_t index) {
    auto track = GetTrack(index);
    return track ? UriForTrack(*track) : "";
}

std::string LocalPlaybackService::UriForTrack(const api::Track& track) {
    const auto origin = this->playQueue.TrackLibrary();
    return origin
        ? origin->Service()->GetResourceLocator().GetTrackUri(track.Id(), std::string(track.Filename()))
        : std::string{};
}

ITransport::Gain LocalPlaybackService::GainForTrack(const api::Track& track) {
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

mc_result LocalPlaybackService::PlayOrderedIds(
    const library::Library::Shared& trackLibrary, std::span<const int64_t> ids, size_t index) {
    const auto prepared = this->PrepareTrackLibrary(trackLibrary, TrackOperation::Play);
    if (prepared != MC_OK) {
        return prepared;
    }
    StateVersion queueVersion;
    const auto status = this->playQueue.ReplaceForPlayback(ids, trackLibrary, queueVersion);
    if (status != MC_OK) {
        return status;
    }
    this->pendingRestore.reset();
    if (index < ids.size()) {
        this->PlayAt(index, ITransport::StartMode::Immediate, 0, {}, queueVersion);
    }
    this->messageQueue.Post(Message::Create(this, MESSAGE_NOTIFY_RESET));
    return MC_OK;
}

void LocalPlaybackService::InvalidateDisconnectedLibrary() {
    bool staleTrack;
    {
        std::lock_guard lock(this->playingTrackMutex);
        staleTrack = this->playingTrackLibrary &&
            !this->playingTrackLibrary->Matches(this->playingTrackLibrary->Service().get());
    }
    if (!staleTrack && this->playQueue.TrackLibraryAvailable()) {
        return;
    }
    /* a replacement database can already be offline by the time this runs.
    only a change of identity invalidates the queued IDs. */
    if (const auto source = this->playQueue.TrackLibrary(); source && source->IsRetired()) {
        this->playQueue.Clear();
    }
    this->playQueue.CancelTrackLookup();
    this->playQueue.CancelNextEntry();
    /* a disconnect interrupts a restore without cancelling it like an explicit Stop. */
    this->transport->Stop();
    /* A terminal stream event can be filtered once its library is disconnected. */
    this->OnTrackChanged(PlaybackQueue::NoPosition, {});
}

std::optional<api::Track> LocalPlaybackService::GetActiveTrack(library::Library::Shared* trackLibrary) {
    const auto stream = this->transport->GetStreamState();
    if (stream != StreamState::Buffering && stream != StreamState::Buffered &&
        GetPlaybackState() == PlaybackState::Stopped)
    {
        return {};
    }

    std::lock_guard lock(this->playingTrackMutex);
    if (!this->playingTrack || !this->playingTrackLibrary ||
        !this->playingTrackLibrary->Matches(this->playingTrackLibrary->Service().get()))
    {
        return {};
    }
    if (trackLibrary) {
        *trackLibrary = this->playingTrackLibrary;
    }
    return this->playingTrack;
}

mc_playback_status LocalPlaybackService::GetStatus() const {
    mc_playback_status status = MC_PLAYBACK_STATUS_DEFAULT;
    status.availability = MC_PLAYBACK_READY;
    status.result = MC_OK;
    return status;
}

mc_result LocalPlaybackService::Control(mc_playback_command command) {
    switch (command) {
        case MC_PLAYBACK_TOGGLE_PAUSE:
            return this->PauseOrResume();
        case MC_PLAYBACK_STOP:
            this->Stop();
            break;
        case MC_PLAYBACK_NEXT:
            this->Next();
            break;
        case MC_PLAYBACK_PREVIOUS:
            this->Previous();
            break;
        case MC_PLAYBACK_SEEK_BACK:
            this->SetPosition(this->GetPosition() - 10.0);
            break;
        case MC_PLAYBACK_SEEK_FORWARD:
            this->SetPosition(this->GetPosition() + 10.0);
            break;
        case MC_PLAYBACK_SEEK_BACK_PROPORTIONAL:
            this->SetPosition(this->GetPosition() - 0.05f * this->GetDuration());
            break;
        case MC_PLAYBACK_SEEK_FORWARD_PROPORTIONAL:
            this->SetPosition(this->GetPosition() + 0.05f * this->GetDuration());
            break;
        case MC_PLAYBACK_VOLUME_UP: {
            const auto volume = this->GetVolume();
            this->SetVolume(volume + (std::round(volume * 100.0) >= 10.0 ? 0.05 : 0.01));
            break;
        }
        case MC_PLAYBACK_VOLUME_DOWN: {
            const auto volume = this->GetVolume();
            this->SetVolume(volume - (std::round(volume * 100.0) > 10.0 ? 0.05 : 0.01));
            break;
        }
        case MC_PLAYBACK_TOGGLE_MUTE:
            this->ToggleMute();
            break;
        case MC_PLAYBACK_TOGGLE_REPEAT:
            this->ToggleRepeatMode();
            break;
        case MC_PLAYBACK_TOGGLE_SHUFFLE:
            if (this->Queue().Count()) {
                this->pendingRestore.reset();
                this->Queue().ToggleShuffle();
            }
            break;
        case MC_PLAYBACK_PAUSE:
            return this->Pause();
        case MC_PLAYBACK_RESUME:
            return this->Resume();
        default:
            return MC_ERROR_UNSUPPORTED;
    }
    return MC_OK;
}

mc_result LocalPlaybackService::GetState(mc_playback_state& playbackState) {
    const auto stream = this->GetStreamState();
    switch (this->GetPlaybackState()) {
        case PlaybackState::Stopped:
            playbackState.transport_state = MC_PLAYBACK_STOPPED;
            break;
        case PlaybackState::Paused:
            playbackState.transport_state = MC_PLAYBACK_PAUSED;
            break;
        case PlaybackState::Prepared:
            playbackState.transport_state = MC_PLAYBACK_PREPARED;
            break;
        case PlaybackState::Playing:
            playbackState.transport_state = MC_PLAYBACK_PLAYING;
            break;
    }
    playbackState.position = this->GetPosition();
    playbackState.duration = this->GetDuration();
    playbackState.volume = this->GetVolume();
    playbackState.muted = this->IsMuted();
    playbackState.shuffled = this->Queue().IsShuffled();
    if (const auto track = this->GetPlaying()) {
        playbackState.has_replay_gain = track->ReplayGain().has_value();
    }
    switch (this->GetRepeatMode()) {
        case RepeatMode::None:
            playbackState.repeat = MC_PLAYBACK_REPEAT_OFF;
            break;
        case RepeatMode::Track:
            playbackState.repeat = MC_PLAYBACK_REPEAT_TRACK;
            break;
        case RepeatMode::List:
            playbackState.repeat = MC_PLAYBACK_REPEAT_LIST;
            break;
    }
    switch (stream) {
        case StreamState::Stopped:
            playbackState.stream = MC_PLAYBACK_STREAM_STOPPED;
            break;
        case StreamState::Buffering:
            playbackState.stream = MC_PLAYBACK_STREAM_BUFFERING;
            break;
        case StreamState::Buffered:
            playbackState.stream = MC_PLAYBACK_STREAM_BUFFERED;
            break;
        case StreamState::Playing:
            playbackState.stream = MC_PLAYBACK_STREAM_PLAYING;
            break;
        case StreamState::AlmostDone:
            playbackState.stream = MC_PLAYBACK_STREAM_ALMOST_DONE;
            break;
        case StreamState::Finished:
            playbackState.stream = MC_PLAYBACK_STREAM_FINISHED;
            break;
        case StreamState::Destroyed:
            playbackState.stream = MC_PLAYBACK_STREAM_DESTROYED;
            break;
        case StreamState::OpenFailed:
            playbackState.stream = MC_PLAYBACK_STREAM_OPEN_FAILED;
            break;
    }
    return MC_OK;
}

mc_result LocalPlaybackService::CurrentTrack(mc_track_ref& track) {
    auto playing = this->GetActiveTrack(&track.library);
    if (!playing) {
        return MC_ERROR_NOT_FOUND;
    }
    track.id = playing->Id();
    return MC_OK;
}

mc_result LocalPlaybackService::CurrentMetadata(mc_track_page& page) {
    auto playing = this->GetActiveTrack();
    if (!playing) {
        return MC_ERROR_NOT_FOUND;
    }

    /* Project the track playback loaded before publishing the change event. */
    page.names = { MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_DURATION,
        MC_TRACK_FIELD_GENRE, MC_TRACK_FIELD_EXTERNAL_ID, MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_DISC,
        MC_TRACK_FIELD_ALBUM_ID, MC_TRACK_FIELD_ALBUM_ARTIST, MC_TRACK_FIELD_ALBUM_ARTIST_ID,
        MC_TRACK_FIELD_VISUAL_ARTIST_ID, MC_TRACK_FIELD_VISUAL_GENRE_ID, MC_TRACK_FIELD_THUMBNAIL_ID };
    query::ProjectedTrackPage::Row row { playing->Id(), {} };
    row.replayGain = playing->ReplayGain();
    row.fields.reserve(page.names.size());
    for (const auto& field : page.names) {
        const auto value = playing->Value(field);
        if (!value.data()) {
            row.fields.emplace_back();
        }
        else {
            row.fields.push_back({ std::string(value) });
        }
    }
    page.rows.push_back(std::move(row));
    return MC_OK;
}

mc_result LocalPlaybackService::GetQueueSnapshot(mc_play_queue& queue) {
    const auto playing = this->GetPlaybackState() == PlaybackState::Stopped
        ? std::nullopt : this->GetPlaying();
    return this->Queue().Snapshot(queue, playing);
}

mc_result LocalPlaybackService::PrepareTrackLibrary(
    const library::Library::Shared& library, TrackOperation operation)
{
    if (!library || !library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    const auto& source = library->Service();
    if (!library->Matches(source.get())) {
        return MC_ERROR_NOT_FOUND;
    }
    auto current = this->playQueue.TrackLibrary();
    if (!current) {
        std::lock_guard lock(this->playingTrackMutex);
        current = this->playingTrackLibrary;
    }
    if (!current || !current->SameLibrary(*library)) {
        const auto stream = this->GetStreamState();
        const bool active = this->playQueue.HasPendingStart() || stream == StreamState::Buffering ||
            stream == StreamState::Buffered || this->GetPlaybackState() != PlaybackState::Stopped;
        if (operation != TrackOperation::Play &&
            (active || (operation == TrackOperation::Insert && this->playQueue.Count())))
        {
            return MC_ERROR_LIBRARY_MISMATCH;
        }
        if (current) {
            this->ResetPlaybackSource();
        }
        this->ObserveSource(source);
    }
    return MC_OK;
}

mc_result LocalPlaybackService::Play(const TrackListData& tracks, size_t index) {
    return this->PlayOrderedIds(tracks.library, tracks.ids, index);
}

mc_result LocalPlaybackService::Insert(const TrackListData& tracks, mc_playback_track_action placement) {
    if (tracks.ids.empty()) {
        return this->Queue().Insert(tracks.library, tracks.ids, placement);
    }
    const auto status = this->PrepareTrackLibrary(tracks.library, TrackOperation::Insert);
    if (status != MC_OK) {
        return status;
    }
    const auto inserted = this->Queue().Insert(tracks.library, tracks.ids, placement);
    if (inserted == MC_OK) {
        this->pendingRestore.reset();
    }
    return inserted;
}

mc_result LocalPlaybackService::ReplaceQueue(const TrackListData& tracks) {
    const auto status = this->PrepareTrackLibrary(tracks.library, TrackOperation::Replace);
    if (status != MC_OK) {
        return status;
    }
    const auto replaced = this->Queue().Replace(tracks, this->GetPlaying());
    if (replaced == MC_OK) {
        this->pendingRestore.reset();
    }
    return replaced;
}

mc_result LocalPlaybackService::HotSwapQueue(const TrackListData& tracks, size_t index) {
    const auto status = this->PrepareTrackLibrary(tracks.library, TrackOperation::Replace);
    if (status != MC_OK) {
        return status;
    }
    const auto replaced = this->Queue().HotSwap(tracks, index, this->GetPlaying());
    if (replaced == MC_OK) {
        this->pendingRestore.reset();
    }
    return replaced;
}

mc_result LocalPlaybackService::PlayQueueEntry(const mc_play_queue& queue, size_t index) {
    const auto status = this->Queue().ValidateIndex(queue, index);
    if (status == MC_OK) {
        this->Play(index, queue.queueVersion);
    }
    return status;
}

mc_result LocalPlaybackService::MoveQueueEntry(const mc_play_queue& queue, size_t from, size_t to) {
    const auto status = this->Queue().Move(queue, from, to);
    if (status == MC_OK) {
        this->pendingRestore.reset();
    }
    return status;
}

mc_result LocalPlaybackService::RemoveQueueEntry(const mc_play_queue& queue, size_t index) {
    const auto status = this->Queue().Remove(queue, index);
    if (status == MC_OK) {
        this->pendingRestore.reset();
    }
    return status;
}

mc_result LocalPlaybackService::ClearQueue() {
    this->pendingRestore.reset();
    this->Queue().Clear();
    return MC_OK;
}
