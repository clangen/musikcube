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
#include <musikcore/library/LibraryUuid.h>
#include <musikcore/library/TrackListData.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/query/TrackMetadataQuery.h>
#include <musikcore/library/query/MarkTrackPlayedQuery.h>
#include <musikcore/library/query/PersistedPlayQueueQuery.h>
#include <musikcore/message-queue.hpp>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/audio/PlaybackGainSettings.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/support/Common.h>
#include <fstream>
#ifdef _WIN32
#include <share.h>
#else
#include <sys/file.h>
#endif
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

#define POST(instance, type, user1, user2)                                                                             \
    this->messageQueue.Post(musik::core::runtime::Message::Create(instance, type, user1, user2));

#define POST_DELAYED(instance, type, user1, user2, afterMs)                                                            \
    this->messageQueue.Post(musik::core::runtime::Message::Create(instance, type, user1, user2), afterMs);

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
, playQueue(this->apiEvents,
      [this](auto change) {
          this->QueueChanged(change);
      })
, configuredLibrary(library)
, playbackPrefs(Settings::ForComponent(components::Playback))
, appPrefs(Settings::ForComponent(components::Settings))
, transport(std::move(transport))
, repeatMode(RepeatMode::None)
, timeChangeMode(TimeChangeMode::Seek)
, seekPosition(-1.0f)
, messageQueue(messageQueue) {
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
        .stream = this->transport->StreamEvent.Subscribe([this](auto state, const std::string&, StreamId streamId) {
            this->OnStreamEvent(state, streamId);
        }),
        .playback = this->transport->PlaybackEvent.Subscribe([this](auto state, StreamId streamId) {
            this->OnPlaybackEvent(state, streamId);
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

/* compare the exact file loaded at startup. another player can replace it
with a queue of the same size or clear it while this player is running. */
static std::optional<std::string> readSession(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        std::error_code error;
        if (!std::filesystem::exists(path, error) && !error) {
            return std::string {};
        }
        return std::nullopt;
    }
    const auto length = input.tellg();
    if (length < 0) {
        return std::nullopt;
    }
    std::string data(static_cast<size_t>(length), '\0');
    if (!input.seekg(0).read(data.data(), length)) {
        return std::nullopt;
    }
    return data;
}

/* serialize the comparison and replacement across processes. keep the lock
file in place so all writers lock the same file even after a rename. */
static auto lockSession(std::filesystem::path path) {
    path += ".lock";
    using Lock = std::unique_ptr<FILE, decltype(&fclose)>;
#ifdef _WIN32
    return Lock(_wfsopen(path.c_str(), L"ab", _SH_DENYRW), fclose);
#else
    Lock lock(fopen(path.c_str(), "a"), fclose);
    if (lock && flock(fileno(lock.get()), LOCK_EX | LOCK_NB) != 0) {
        lock.reset();
    }
    return lock;
#endif
}

/* a saved id has no meaning until a library with the recorded UUID opens. */
static std::vector<PlaybackQueue::Entry> readEntries(const nlohmann::json& session) {
    const auto& version = session.at("version");
    if (!version.is_number_integer() || version != 2 || session.contains("uuid")) {
        return {};
    }
    const auto sources = session.at("sources").get<std::vector<std::string>>();
    std::set<std::string> unique;
    for (const auto& uuid : sources) {
        if (!IsLibraryUuid(uuid) || !unique.insert(uuid).second) {
            return {};
        }
    }

    const auto& tracks = session.at("tracks");
    if (!tracks.is_array()) {
        return {};
    }
    std::vector<PlaybackQueue::Entry> rows;
    rows.reserve(tracks.size());
    for (const auto& row : tracks) {
        if (!row.is_array() || row.size() != 2 || !row[0].is_number_integer() ||
            row[0].get<uint64_t>() >= sources.size())
        {
            return {};
        }
        const auto& id = row[1];
        if (!id.is_number_integer() || id.get<int64_t>() <= 0) {
            return {};
        }
        const auto source = row[0].get<size_t>();
        rows.push_back({ .id = id.get<int64_t>(), .library = {}, .uuid = sources[source] });
    }
    return rows;
}

void LocalPlaybackService::Initialize() {
    this->messageQueue.Remove(this, MESSAGE_LOAD_PLAYBACK_CONTEXT);
    loadSettings(*this->transport, *this, *this->playbackPrefs);
    this->originalSession = readSession(sessionPath());
    if (!this->originalSession || this->originalSession->empty() || this->playQueue.Count() ||
        !this->appPrefs->GetBool(keys::SaveSessionOnExit, true))
    {
        return;
    }
    const auto session = nlohmann::json::parse(*this->originalSession, nullptr, false);
    if (!session.is_object()) {
        return;
    }
    try {
        auto entries = readEntries(session);
        const auto& index = session.at("index");
        const auto position = session.at("position").get<double>();
        if (entries.empty() || !std::isfinite(position) || position < 0.0 || !index.is_number_integer() ||
            (index != -1 && index.get<uint64_t>() >= entries.size()))
        {
            return;
        }
        decltype(this->unresolved) unresolved;
        for (const auto& entry : entries) {
            unresolved[entry.uuid].push_back(entry.id);
        }
        this->playQueue.RestoreEntries(std::move(entries));
        this->unresolved = std::move(unresolved);
        if (index != -1) {
            this->pendingRestore = ResumePoint { this->playQueue.TokenAt(index.get<size_t>()), position };
        }
    }
    catch (const nlohmann::json::exception&) {
        return;
    }
    this->RestoreSession(ffi::CreateLibrary(this->configuredLibrary.lock()));
}

void LocalPlaybackService::QueueChanged(PlaybackQueue::Change change) {
    using Change = PlaybackQueue::Change;
    if (!this->apiEvents->IsOwnerThread()) {
        this->apiEvents->Post([this, change] {
            this->QueueChanged(change);
        });
        return;
    }

    if (change.kind == Change::Reset || change.kind == Change::Replace) {
        this->recentTracks.clear();
        this->messageQueue.Remove(this, MESSAGE_PREPARE_NEXT_TRACK);
        this->skipped.clear();
        this->pendingRestore.reset();
        this->unresolved.clear();
        const auto index = this->playQueue.CurrentIndex();
        const auto token = this->playQueue.TokenAt(index);
        if (change.kind == Change::Replace && this->Starting()) {
            this->pending->entry.token = token;
            this->pending->index = index;
        }
        else {
            this->CancelLookup();
            if (this->active) {
                this->active->token = token;
                this->active->index = index;
            }
        }
    }
    else if (this->pending && this->pending->entry.token &&
        this->playQueue.IndexOf(this->pending->entry.token, this->pending->index) == PlaybackQueue::NoPosition)
    {
        this->CancelLookup();
    }

    if (Change::SourcesChanged(change.kind)) {
        this->ObserveSources();
    }
    if (change.shuffleChanged) {
        POST(this, MESSAGE_MODE_CHANGED, 0, 0);
    }
    this->ReconcileNext();
    POST(this, MESSAGE_NOTIFY_EDITED, 0, 0);
}

void LocalPlaybackService::ObserveSources() {
    auto sources = this->playQueue.Sources();
    if (this->active) {
        sources.push_back(this->active->library);
    }
    if (this->Starting()) {
        sources.push_back(this->pending->entry.library);
    }

    std::set<LibraryService::Shared> watched;
    for (const auto& source : sources) {
        const auto& service = source->Service();
        watched.insert(service);
        auto [it, added] = this->sourceChanges.try_emplace(service);
        if (!added) {
            continue;
        }
        auto& events = it->second;
        if (auto* indexer = service->Indexer()) {
            /* the worker must never wait for the playback thread. */
            events.indexed = indexer->Events.Subscribe([this](const mc_indexer_event& event) {
                if (event.type == MC_INDEXER_FINISHED || event.type == MC_INDEXER_CANCELLED ||
                    event.type == MC_INDEXER_FAILED)
                {
                    this->metadataInvalidated = true;
                }
            });
        }
        if (source->Kind() == LibraryService::Type::Remote) {
            events.connection = service->ConnectionStateChanged.Subscribe([this](auto) {
                this->messageQueue.Post(Message::Create(this, MESSAGE_SOURCE_CHANGED));
            });
            if (!source->Matches(service.get())) {
                POST(this, MESSAGE_SOURCE_CHANGED, 0, 0);
            }
        }
    }
    std::erase_if(this->sourceChanges, [&](const auto& pair) {
        return !watched.contains(pair.first);
    });
}

void LocalPlaybackService::RestoreSession(const library::Library::Shared& source) {
    if (!source || !this->unresolved.contains(source->Uuid()) || this->verifying.contains(source->Uuid()) ||
        !source->Matches(source->Service().get()))
    {
        return;
    }
    if (source->Kind() == LibraryService::Type::Remote) {
        if (this->playQueue.BindSaved(source)) {
            this->unresolved.erase(source->Uuid());
            this->TryResume();
        }
        return;
    }

    /* only restored entries have a UUID without a library. edits can
    move or remove them, but cannot create another unresolved entry. */
    const auto& ids = this->unresolved.at(source->Uuid());
    auto query = std::make_shared<PersistedPlayQueueQuery>(ids);
    /* keep the writer on the owner thread. a worker cannot shut itself
    down if the last tab closes while the query is running. */
    this->verifying.emplace(source->Uuid(), source);
    auto verified = [this, query, uuid = source->Uuid()] {
        auto verifiedLibrary = this->verifying.extract(uuid);
        if (verifiedLibrary.empty() || !this->unresolved.contains(uuid)) {
            return;
        }
        auto token = this->pendingRestore ? this->pendingRestore->token : 0;
        if (query->GetStatus() != db::IQuery::Finished ||
            !this->playQueue.BindSaved(verifiedLibrary.mapped(), &query->VisibleIds(), &token))
        {
            musik::debug::warning("LocalPlaybackService", "Could not verify the saved queue");
            return;
        }
        this->unresolved.erase(uuid);
        if (this->pendingRestore && this->pendingRestore->token != token) {
            /* Only a database deletion moves the resume point. A user removal
            cancels it, and a different occurrence never inherits a seek. */
            this->pendingRestore.reset();
            if (this->appPrefs->GetBool(keys::ResumePlaybackOnStartup, false)) {
                if (!token && this->repeatMode == RepeatMode::List) {
                    token = this->playQueue.TokenAt(0);
                }
                if (token) {
                    this->pendingRestore = ResumePoint { token, 0.0 };
                }
            }
        }
        this->TryResume();
    };
    if (!source->Enqueue(query,
            [events = this->Events(), verified = std::move(verified)](auto) mutable {
                if (auto owner = events.lock()) {
                    owner->Post(std::move(verified));
                }
            }))
    {
        this->verifying.erase(source->Uuid());
        musik::debug::warning("LocalPlaybackService", "Could not submit saved queue verification");
    }
}

void LocalPlaybackService::TryResume() {
    if (!this->pendingRestore || this->pendingRestore->starting) {
        return;
    }
    auto& point = *this->pendingRestore;
    auto index = this->playQueue.IndexOf(point.token);
    if (index == PlaybackQueue::NoPosition) {
        this->pendingRestore.reset();
        return;
    }
    const bool resume = this->appPrefs->GetBool(keys::ResumePlaybackOnStartup, false);
    if (!this->playQueue.Available(index)) {
        if (!resume) {
            return;
        }
        index = this->playQueue.NextIndexFrom(index, this->repeatMode);
        if (index == PlaybackQueue::NoPosition) {
            return;
        }
        point = ResumePoint { this->playQueue.TokenAt(index), 0.0 };
    }
    point.starting = true;
    const auto mode = resume ? ITransport::StartMode::Immediate : ITransport::StartMode::Wait;
    this->PlayAt(index, mode, point.position, [this] {
        this->QueueEdited.Publish();
    });
}

static nlohmann::json savedQueue(const std::vector<PlaybackQueue::Entry>& entries) {
    std::vector<std::string> sources;
    std::vector<library::Library::Shared> libraries;
    std::map<std::string, size_t> indices;
    for (const auto& entry : entries) {
        const auto& uuid = entry.library ? entry.library->Uuid() : entry.uuid;
        const auto [it, added] = indices.emplace(uuid, sources.size());
        if (added) {
            if (!IsLibraryUuid(uuid)) {
                return {};
            }
            sources.push_back(uuid);
            libraries.push_back(entry.library);
        }
        else {
            /* A new entry can already have a live handle while restored rows
            from the same library are still waiting for verification. */
            auto& previous = libraries[it->second];
            if (!previous) {
                previous = entry.library;
            }
            else if (entry.library && !previous->SameLibrary(*entry.library)) {
                musik::debug::warning("LocalPlaybackService", "Cannot save different libraries with the same UUID");
                return {};
            }
        }
    }
    if (sources.empty()) {
        return {};
    }
    nlohmann::json session;
    auto& tracks = session["tracks"] = nlohmann::json::array();
    session["version"] = 2;
    session["sources"] = sources;
    for (const auto& entry : entries) {
        const auto& uuid = entry.library ? entry.library->Uuid() : entry.uuid;
        tracks.push_back({ indices.at(uuid), entry.id });
    }
    return session;
}

void LocalPlaybackService::SavePlaybackContext() {
    if (!this->appPrefs->GetBool(keys::SaveSessionOnExit, true)) {
        return;
    }

    const auto path = sessionPath();
    const auto lock = lockSession(path);
    if (!lock || !this->originalSession) {
        musik::debug::warning("LocalPlaybackService", "Could not safely save the playback session");
        return;
    }
    if (readSession(path) != this->originalSession) {
        musik::debug::warning("LocalPlaybackService", "Leaving a changed playback session untouched");
        return;
    }

    std::error_code error;
    auto session = savedQueue(this->playQueue.Entries());
    if (session.is_null()) {
        std::filesystem::remove(path, error);
        if (error) {
            musik::debug::warning("LocalPlaybackService", "Could not clear the saved queue");
        }
        return;
    }

    auto index = this->playQueue.CurrentIndex();
    const bool active = index < this->playQueue.Count() && this->GetPlaybackState() != PlaybackState::Stopped;
    double position = active && this->GetDuration() > 0.0 ? this->GetPosition() : 0.0;
    if (!active) {
        index = PlaybackQueue::NoPosition;
        if (this->pendingRestore) {
            index = this->playQueue.IndexOf(this->pendingRestore->token);
            if (index != PlaybackQueue::NoPosition) {
                position = this->pendingRestore->position;
            }
        }
    }
    session["index"] = index == PlaybackQueue::NoPosition ? -1 : static_cast<int64_t>(index);
    session["position"] = position;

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

    this->sourceChanges.clear();
    this->outputReload.Reset();
    this->stopped = true;
    this->CancelLookup();

    this->transportConnections = {};
    this->apiEvents->Close();
    this->verifying.clear();
    this->SavePlaybackContext();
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
    this->lookupFailed = false;
    this->skipped.clear();
    this->pendingRestore.reset();
    this->CancelLookup();
    this->CancelPendingSeek();
    this->messageQueue.Remove(this, MESSAGE_PREPARE_NEXT_TRACK);
    this->next.reset();
    /* A replacement can stop before publishing its first event. Its final
    event won't match the previously published stream, so release that now. */
    const bool stale = this->published && this->published != this->active;
    this->active.reset();
    this->transport->Stop();
    if (stale) {
        this->PublishTrack();
    }
}

bool LocalPlaybackService::Starting() const {
    return this->pending && this->pending->start.has_value();
}

void LocalPlaybackService::CancelLookup() {
    if (this->pending) {
        this->pending.reset();
        this->messageQueue.Remove(this, MESSAGE_METADATA_TIMEOUT);
    }
}

void LocalPlaybackService::LookupFailed(const Lookup& request, const char* reason) {
    musik::debug::warning("LocalPlaybackService", "Could not play track " +
        std::to_string(request.entry.id) + ": " + reason);
    if (request.start) {
        this->lookupFailed = true;
        if (!this->active && this->published) {
            this->PublishTrack();
        }
        this->ObserveSources();
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_STREAM);
        if (!this->pendingRestore) {
            return;
        }
        this->pendingRestore.reset();
        if (request.start->mode != ITransport::StartMode::Immediate) {
            return;
        }
    }
    this->Skip(request.entry.token);
}

void LocalPlaybackService::ResolveTrack(Lookup request) {
    this->CancelLookup();
    const auto& entry = request.entry;
    const auto library = entry.library;
    if (this->metadataInvalidated.exchange(false)) {
        this->recentTracks.clear();
    }
    for (const auto& cached : this->recentTracks) {
        if (cached.track.Id() == entry.id && cached.library.lock() == library) {
            this->TrackReady(std::move(request), cached.track);
            return;
        }
    }

    if (request.start) {
        /* silence the old stream while retaining its endpoint during lookup. */
        this->active.reset();
        this->next.reset();
        this->transport->StopForReplacement();
    }
    const auto timeout = std::max<int64_t>(1, this->appPrefs->GetInt(keys::PlaybackTrackQueryTimeoutMs, 30000));
    this->messageQueue.Post(Message::Create(this, MESSAGE_METADATA_TIMEOUT), timeout);
    auto query = std::make_shared<TrackMetadataQuery>(entry.id);
    const auto connection = library->ConnectionVersion();
    this->pending = std::make_shared<Lookup>(std::move(request));

    /* only the dispatcher claims the request. cancellation can win even
    after the library worker has posted a successful reply. */
    auto deliver = [this, weak = std::weak_ptr(this->pending), query, connection] {
        auto request = weak.lock();
        if (!request || request != this->pending) {
            return;
        }
        const auto& library = request->entry.library;
        const auto track = query->GetStatus() == db::IQuery::Finished ? query->Result() : std::nullopt;
        if (!track || track->Id() != request->entry.id || !library->Matches(library->Service().get()) ||
            library->ConnectionVersion() != connection)
        {
            this->CancelLookup();
            this->LookupFailed(*request, "the library could not load the track.");
            return;
        }
        this->CancelLookup();
        /* keep previous, current and next warm for remote navigation. */
        this->recentTracks.push_front(CachedTrack {
            .track = *track,
            .library = library,
        });
        if (this->recentTracks.size() > 3) {
            this->recentTracks.pop_back();
        }
        this->TrackReady(std::move(*request), *track);
    };
    if (!library->Enqueue(query,
            [events = this->Events(), deliver = std::move(deliver)](auto) mutable {
                if (auto owner = events.lock()) {
                    owner->Post(std::move(deliver));
                }
            }))
    {
        auto failed = this->pending;
        this->CancelLookup();
        this->LookupFailed(*failed, "the library could not start the track lookup.");
    }
}

void LocalPlaybackService::TrackReady(Lookup request, const api::Track& track) {
    const auto& entry = request.entry;
    const auto uri =
        entry.library->Service()->GetResourceLocator().GetTrackUri(entry.id, std::string(track.Filename()));
    if (uri.empty()) {
        this->LookupFailed(request, "the library returned no audio location.");
        return;
    }
    auto stream = std::make_shared<Stream>(Stream {
        .id = {},
        .token = entry.token,
        .index = request.index,
        .library = entry.library,
        .track = track,
        .automatic = !request.start || (this->pendingRestore && request.start->mode == ITransport::StartMode::Immediate),
    });
    const auto gain = this->GainForTrack(track);
    if (!request.start) {
        if (this->playQueue.IndexOf(entry.token, request.index) == PlaybackQueue::NoPosition) {
            return;
        }
        /* The worker can already be stopped while its failure or end-of-track
        event waits for dispatch. Let that event decide whether to advance. */
        if (this->active) {
            stream->id = this->transport->PrepareNextTrack(uri, gain);
            if (!stream->id) {
                this->Skip(entry.token);
            }
            else {
                this->next = std::move(stream);
            }
            return;
        }
        /* The previous track ended while we were waiting on the library.
        An explicit Stop cancels the lookup, so only natural completion gets here. */
        request.start = Start { ITransport::StartMode::Immediate, 0.0, {} };
    }

    const auto& command = *request.start;
    auto start = [&] {
        this->lookupFailed = false;
        this->requestedStartMode = command.mode;
        this->next.reset();
        stream->id = this->transport->Start(uri, gain, command.mode);
        this->active = std::move(stream);
        if (command.position > 0.0) {
            this->transport->SetPosition(command.position);
        }
    };
    if (!this->playQueue.Start(entry.token, request.index, start)) {
        if (stream->automatic) {
            this->pendingRestore.reset();
            this->Skip(entry.token);
        }
        else {
            this->LookupFailed(request, "the track is no longer available.");
        }
        return;
    }
    if (command.started) {
        command.started();
    }
}

void LocalPlaybackService::Retire() {
    this->CancelPendingSeek();
}

void LocalPlaybackService::CancelPendingSeek() {
    this->messageQueue.Remove(this, MESSAGE_SEEK);
    this->seekPosition = -1.0;
}

void LocalPlaybackService::Promote() {
    this->CancelPendingSeek();
    this->active = std::move(this->next);
    this->playQueue.Select(this->active->token, this->active->index);
}

void LocalPlaybackService::ReconcileNext() {
    if (!this->active || this->Starting()) {
        return;
    }
    /* an edit can change the next playable occurrence several positions
    away, for example when all intervening libraries are offline. */
    const auto index = this->playQueue.NextIndexFrom(this->playQueue.CurrentIndex(), this->repeatMode);
    const auto token = this->playQueue.TokenAt(index);
    if (this->next) {
        if (this->next->token == token) {
            this->next->index = index;
            return;
        }
        if (!this->transport->CancelNextTrack(this->next->id)) {
            /* the worker already switched players. keep the new stream
            so its queued events can still publish the correct track. */
            this->Promote();
        }
        else {
            this->next.reset();
        }
    }
    if (this->pending && this->pending->entry.token == token) {
        this->pending->index = index;
        return;
    }
    this->CancelLookup();
    this->messageQueue.Debounce(Message::Create(this, MESSAGE_PREPARE_NEXT_TRACK));
}

void LocalPlaybackService::Skip(uint64_t token) {
    if (!token || !this->skipped.insert(token).second) {
        return;
    }
    /* A cache hit can fail synchronously. Yield between attempts and follow
    the failed occurrence through edits instead of saving its old position. */
    this->messageQueue.Debounce(Message::Create(this, MESSAGE_PREPARE_NEXT_TRACK, token));
}

void LocalPlaybackService::PrepareNextTrack(uint64_t failed) {
    if ((!this->active && !failed) || this->pending || this->next) {
        return;
    }
    const auto after = failed ? this->playQueue.IndexOf(failed) : this->playQueue.CurrentIndex();
    if (failed && after == PlaybackQueue::NoPosition) {
        return;
    }
    const auto repeat = failed && this->repeatMode == RepeatMode::Track ? RepeatMode::None : this->repeatMode;
    const auto index = this->playQueue.NextIndexFrom(after, repeat);
    auto entry = this->playQueue.EntryAt(index);
    if (entry && !this->skipped.contains(entry->token)) {
        this->ResolveTrack(Lookup {
            .entry = std::move(*entry),
            .index = index,
            .start = {},
        });
    }
}

void LocalPlaybackService::SetRepeatMode(RepeatMode mode) {
    if (this->repeatMode != mode) {
        this->repeatMode = mode;
        this->ReconcileNext();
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
    const auto streamId = StreamId::FromValue(message.UserData2());
    if ((type == MESSAGE_MARK_TRACK_PLAYED || type == MESSAGE_MARK_TRACK_PLAYING) &&
        (!this->active || streamId != this->active->id))
    {
        return;
    }
    if (type == MESSAGE_LOAD_PLAYBACK_CONTEXT) {
        this->Initialize();
    }
    else if (type == MESSAGE_SOURCE_CHANGED) {
        this->InvalidateDisconnectedLibrary();
    }
    else if (type == MESSAGE_MARK_TRACK_PLAYED) {
        this->lastFm.Scrobble(this->active->track);
        this->MarkTrackAsPlayed(message.UserData1());
    }
    else if (type == MESSAGE_MARK_TRACK_PLAYING) {
        this->lastFm.UpdateNowPlaying(this->active->track);
    }
    else if (type == MESSAGE_STREAM_EVENT) {
        const auto state = static_cast<StreamState>(message.UserData1());
        const bool opening =
            state == StreamState::Playing || state == StreamState::Buffering || state == StreamState::Buffered;
        const bool failed = state == StreamState::OpenFailed || state == StreamState::OutputFailed;
        if (this->next && this->next->id == streamId) {
            if (failed) {
                if (state == StreamState::OpenFailed) {
                    this->Skip(this->next->token);
                }
                this->next.reset();
                if (this->transport->GetPlaybackState() == PlaybackState::Stopped) {
                    this->active.reset();
                    this->PublishTrack();
                }
                this->apiEvents->Notify(MC_PLAYBACK_CHANGED_STREAM);
                return;
            }
            if (!opening) {
                return;
            }
            this->Promote();
        }
        const bool terminal = failed || state == StreamState::Stopped || state == StreamState::Destroyed;
        /* stop can cancel buffering before playback ever changes state.
        accept the final event for the last published stream in that case. */
        const auto stream = this->active ? this->active : this->published;
        if (!stream || stream->id != streamId || (!this->active && !terminal)) {
            return;
        }
        if (opening) {
            if (state == StreamState::Playing) {
                /* A seek can change the transport state before the decoder opens.
                Only the stream can confirm that audio actually started. */
                this->pendingRestore.reset();
                this->active->automatic = false;
                this->skipped.clear();
            }
            this->PublishTrack(state == StreamState::Playing);
            if (state == StreamState::Playing) {
                this->PrepareNextTrack();
            }
        }
        if (this->active && failed) {
            this->pendingRestore.reset();
            this->CancelLookup();
            if (this->next) {
                this->transport->CancelNextTrack(this->next->id);
                this->next.reset();
            }
            this->messageQueue.Remove(this, MESSAGE_PREPARE_NEXT_TRACK);
            if (state == StreamState::OpenFailed && stream->automatic) {
                this->Skip(stream->token);
            }
        }
        if (terminal && this->transport->GetPlaybackState() == PlaybackState::Stopped) {
            this->active.reset();
            this->PublishTrack();
        }
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_STREAM);
    }
    else if (type == MESSAGE_PLAYBACK_EVENT) {
        const auto eventType = static_cast<PlaybackState>(message.UserData1());
        if (this->active ? streamId != this->active->id : eventType != PlaybackState::Stopped) {
            return;
        }
        if (eventType == PlaybackState::Stopped) {
            this->active.reset();
            this->PublishTrack();
            /* The worker finished before it could use our prepared track.
            Only start it here if the worker hasn't taken it. Explicit Stop
            and output failures have already cancelled any pending handoff. */
            if (this->next && this->transport->CancelNextTrack(this->next->id)) {
                auto late = std::move(this->next);
                this->TrackReady(Lookup { late->Entry(), late->index, {} }, late->track);
            }
        }
        else if (eventType == PlaybackState::Prepared) {
            this->pendingRestore.reset();
            this->PublishTrack();
        }
        this->PlaybackStateChanged.Publish(eventType);
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_STATE);
    }
    else if (type == MESSAGE_PREPARE_NEXT_TRACK) {
        this->PrepareNextTrack(message.UserData1());
    }
    else if (type == MESSAGE_METADATA_TIMEOUT && this->pending) {
        auto failed = this->pending;
        this->CancelLookup();
        this->LookupFailed(*failed, "the library took too long to respond.");
    }
    else if (type == MESSAGE_VOLUME_CHANGED) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_VOLUME);
    }
    else if (type == MESSAGE_MODE_CHANGED) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_MODE);
    }
    else if (type == MESSAGE_TIME_CHANGED) {
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_POSITION);
    }
    else if (type == MESSAGE_NOTIFY_EDITED) {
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

        const auto current = this->active;
        const bool switched = this->SelectConfiguredTransport();
        const bool restart = state != PlaybackState::Stopped || pendingStart;
        if (restart) {
            this->Stop();
        }
        if (!switched) {
            this->transport->ReloadOutput();
        }
        if (restart && current && current->library->Matches(current->library->Service().get())) {
            /* A queue replacement can leave the current stream playing outside
               the queue. Reload that same track without selecting a new row. */
            auto started = [this, startMode] {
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
            };
            auto entry = current->Entry();
            if (index == PlaybackQueue::NoPosition) {
                entry.token = 0;
            }
            this->TrackReady(Lookup {
                .entry = std::move(entry),
                .index = index,
                .start = Start { startMode, time, std::move(started) },
            }, current->track);
        }
    }
}

void LocalPlaybackService::PublishTrack(bool playing) {
    const auto stream = this->active;
    bool changed;
    {
        std::lock_guard lock(this->playingTrackMutex);
        changed = this->published != stream;
        this->published = stream;
    }
    if (changed) {
        this->ObserveSources();
        this->messageQueue.Remove(this, MESSAGE_MARK_TRACK_PLAYED);
        this->messageQueue.Remove(this, MESSAGE_MARK_TRACK_PLAYING);
        this->apiEvents->Notify(MC_PLAYBACK_CHANGED_TRACK);
    }
    this->TrackChanged.Publish(stream ? this->playQueue.CurrentIndex() : PlaybackQueue::NoPosition,
        stream ? std::optional(stream->track) : std::nullopt);
    if (!playing || !stream || stream != this->active || stream->credited) {
        return;
    }

    /* count short tracks immediately. longer tracks earn a play after
    a quarter of their duration or twenty seconds, whichever comes first. */
    stream->credited = true;
    const double duration = this->transport->GetDuration();
    if (duration > 0 && duration < 10.0) {
        this->lastFm.Scrobble(stream->track);
        this->lastFm.UpdateNowPlaying(stream->track);
        this->MarkTrackAsPlayed(stream->track.Id());
    }
    else {
        const int64_t delay = std::min((int64_t) (duration * 0.25f) * 1000LL, 20000LL);
        POST_DELAYED(this, MESSAGE_MARK_TRACK_PLAYED, stream->track.Id(), stream->id.Value(), delay);
        POST_DELAYED(this, MESSAGE_MARK_TRACK_PLAYING, stream->track.Id(), stream->id.Value(), 2500LL);
    }
}

void LocalPlaybackService::MarkTrackAsPlayed(int64_t trackId) {
    const auto& source = this->active->library;
    if (source->Matches(source->Service().get())) {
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

void LocalPlaybackService::PlayAt(size_t index, ITransport::StartMode mode, double position,
    std::function<void()> started, std::optional<StateVersion> expectedQueueVersion) {
    auto entry = this->playQueue.EntryAt(index, expectedQueueVersion);
    if (!entry || !entry->library || !entry->library->Matches(entry->library->Service().get())) {
        return;
    }
    this->CancelPendingSeek();
    this->lookupFailed = false;
    this->skipped.clear();
    this->messageQueue.Remove(this, MESSAGE_PREPARE_NEXT_TRACK);
    this->ResolveTrack(Lookup {
        .entry = std::move(*entry),
        .index = index,
        .start =
            Start {
                .mode = mode,
                .position = position,
                .started = std::move(started),
            },
    });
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

    const auto track = this->active ? std::optional(this->active->track) : this->GetPlaying();

    if (track) {
        if (const auto stored = track->Duration()) {
            return stored->count();
        }
    }
    return 0.0;
}

std::optional<api::Track> LocalPlaybackService::GetPlaying() {
    std::lock_guard lock(this->playingTrackMutex);
    return this->published ? std::optional(this->published->track) : std::nullopt;
}

void LocalPlaybackService::OnStreamEvent(StreamState eventType, StreamId streamId) {
    POST(this, MESSAGE_STREAM_EVENT, static_cast<int64_t>(eventType), streamId.Value());
}

void LocalPlaybackService::OnPlaybackEvent(PlaybackState eventType, StreamId streamId) {
    POST(this, MESSAGE_PLAYBACK_EVENT, (int64_t) eventType, streamId.Value());
}

void LocalPlaybackService::OnVolumeChanged() {
    POST(this, MESSAGE_VOLUME_CHANGED, 0, 0);
}

void LocalPlaybackService::OnTimeChanged(double time) {
    POST(this, MESSAGE_TIME_CHANGED, 0, 0);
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
    return this->Play(TrackListData({ ids.begin(), ids.end() }, trackLibrary), index);
}

void LocalPlaybackService::InvalidateDisconnectedLibrary() {
    const auto source = this->active ? this->active->library : nullptr;
    const bool lost = source && !source->Matches(source->Service().get());
    const bool advance = lost && this->GetPlaybackState() == PlaybackState::Playing;
    const auto next = advance ? this->playQueue.TokenAt(this->playQueue.NextIndex(this->repeatMode)) : 0;
    if (lost) {
        this->Stop();
        this->PublishTrack();
    }
    this->metadataInvalidated = true;
    this->playQueue.RefreshAvailability();
    if (next) {
        this->Play(this->playQueue.IndexOf(next));
    }
}

std::optional<api::Track> LocalPlaybackService::GetActiveTrack(library::Library::Shared* trackLibrary) {
    const auto stream = this->transport->GetStreamState();
    if (stream != StreamState::Buffering && stream != StreamState::Buffered &&
        GetPlaybackState() == PlaybackState::Stopped)
    {
        return {};
    }

    std::lock_guard lock(this->playingTrackMutex);
    if (!this->published) {
        return {};
    }
    const auto& library = this->published->library;
    if (!library->Matches(library->Service().get())) {
        return {};
    }
    if (trackLibrary) {
        *trackLibrary = library;
    }
    return this->published->track;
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
    const auto stream = this->lookupFailed ? StreamState::OpenFailed : this->GetStreamState();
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
        case StreamState::OutputFailed:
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
    const auto playing = this->GetPlaybackState() != PlaybackState::Stopped && this->active == this->published;
    return this->playQueue.Snapshot(queue, playing && this->active ? this->active->token : 0);
}

mc_result LocalPlaybackService::Play(const TrackListData& tracks, size_t index) {
    StateVersion queueVersion;
    const auto status = this->playQueue.ReplaceForPlayback(tracks, queueVersion);
    if (status != MC_OK) {
        return status;
    }
    if (index < tracks.Size()) {
        if (this->published && !this->published->library->SameLibrary(*tracks.LibraryAt(index))) {
            this->Stop();
            this->PublishTrack();
        }
        this->PlayAt(index, ITransport::StartMode::Immediate, 0, {}, queueVersion);
    }
    return MC_OK;
}

mc_result LocalPlaybackService::Insert(const TrackListData& tracks, mc_playback_track_action placement) {
    return this->playQueue.Insert(tracks, placement);
}

mc_result LocalPlaybackService::Replace(const TrackListData& tracks, std::optional<size_t> hint) {
    /* the old stream keeps its library even if the new list has no matching entry. */
    if (this->Starting()) {
        return this->playQueue.Replace(tracks, &this->pending->entry, hint);
    }
    if (this->active) {
        const auto playing = this->active->Entry();
        return this->playQueue.Replace(tracks, &playing, hint);
    }
    return this->playQueue.Replace(tracks, nullptr, hint);
}

mc_result LocalPlaybackService::ReplaceQueue(const TrackListData& tracks) {
    return this->Replace(tracks, {});
}

mc_result LocalPlaybackService::HotSwapQueue(const TrackListData& tracks, size_t index) {
    return this->Replace(tracks, index);
}

mc_result LocalPlaybackService::PlayQueueEntry(const mc_play_queue& queue, size_t index) {
    const auto status = this->Queue().ValidateIndex(queue, index);
    if (status == MC_OK) {
        this->Play(index, queue.queueVersion);
    }
    return status;
}

mc_result LocalPlaybackService::MoveQueueEntry(const mc_play_queue& queue, size_t from, size_t to) {
    return this->Queue().Move(queue, from, to);
}

mc_result LocalPlaybackService::RemoveQueueEntry(const mc_play_queue& queue, size_t index) {
    return this->playQueue.Remove(queue, index);
}

mc_result LocalPlaybackService::ClearQueue() {
    this->playQueue.Clear();
    return MC_OK;
}
