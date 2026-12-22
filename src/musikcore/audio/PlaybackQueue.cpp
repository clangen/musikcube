#include "PlaybackQueue.h"
#include <musikcore/api-impl/sdk/playback-events.h>
#include <musikcore/api-impl/sdk/play-queue.h>
#include <musikcore/message.hpp>
#include <musikcore/debug.h>
#include <musikcore/library/Indexer.h>
#include <musikcore/library/TrackListData.h>
#include <musikcore/library/query/TrackMetadataQuery.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Settings.h>
#include <algorithm>
#include <random>
#include <numeric>
#include <utility>

using namespace musik::core;
using namespace musik::core::audio;
using namespace musik::core::runtime;
using namespace musik::core::prefs;
using namespace musik::core::library::query;

PlaybackQueue::PlaybackQueue(std::weak_ptr<PlaybackEvents> session, runtime::IMessageQueue& messages)
: session(std::move(session))
, messageQueue(messages) {
    this->messageQueue.Register(this);
}

PlaybackQueue::~PlaybackQueue() {
    Shutdown();
}

void PlaybackQueue::Shutdown() {
    ObserveIndexer(nullptr);
    CancelTrackLookup();
    this->messageQueue.Unregister(this);
}

void PlaybackQueue::AdvanceQueueVersion(size_t firstChanged) {
    this->queueVersion.Advance();
    this->cachedTrackList.reset();
    /* appending after `Play()` leaves the requested occurrence in place. */
    if (this->pendingStart >= firstChanged) {
        this->CancelTrackLookup();
    }
}

StateVersion PlaybackQueue::QueueVersion() const {
    std::lock_guard lock(this->mutex);
    return this->queueVersion;
}

mc_result PlaybackQueue::Snapshot(mc_play_queue& queue, const std::optional<api::Track>& playing) {
    std::lock_guard lock(this->mutex);
    queue.lifetime = this->session;
    queue.queueVersion = this->queueVersion;

    /* keep the queue visible during an outage. playback and edits check
    that the source is available before using these IDs. */
    if (!this->cachedTrackList) {
        this->cachedTrackList = std::make_shared<TrackListData>(this->trackIds, this->trackLibrary);
    }
    queue.tracks = this->cachedTrackList;
    const auto index = this->currentIndex;
    if (index < queue.tracks->ids.size()) {
        queue.retainedIndex = index;
    }
    if (playing && index < queue.tracks->ids.size() && queue.tracks->ids[index] == playing->Id()) {
        queue.currentIndex = index;
    }
    queue.shuffled = !this->originalIndices.empty();
    return MC_OK;
}

mc_result PlaybackQueue::Replace(const TrackListData& result, const std::optional<api::Track>& playing) {
    if (!result.library || !result.library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }

    std::lock_guard lock(this->mutex);
    if (!result.library->Matches(result.library->Service().get())) {
        return MC_ERROR_NOT_FOUND;
    }

    /* keep the active transport when loading a different queue. */
    Install(result.ids, result.library);
    ClearMetadata();

    if (playing) {
        const auto found = std::find(this->trackIds.begin(), this->trackIds.end(), playing->Id());
        this->currentIndex = found == this->trackIds.end() ? NoPosition : static_cast<size_t>(found - this->trackIds.begin());
        this->changed.Publish(Change::PrepareNextTrack);
    }

    this->changed.Publish(Change::EntriesChanged);
    return MC_OK;
}

mc_result PlaybackQueue::HotSwap(
    const TrackListData& result, size_t index, const std::optional<api::Track>& playing) {
    if (!result.library || !result.library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }

    std::lock_guard lock(this->mutex);
    if (index >= result.ids.size() || !result.library->Matches(result.library->Service().get())) {
        return MC_ERROR_NOT_FOUND;
    }

    Install(result.ids, result.library);
    if (playing) {
        const auto id = playing->Id();
        if (this->trackIds[index] == id) {
            this->currentIndex = index;
        }
        else {
            const auto found = std::find(this->trackIds.begin(), this->trackIds.end(), id);
            if (found != this->trackIds.end()) {
                this->currentIndex = static_cast<size_t>(found - this->trackIds.begin());
            }
        }
    }
    this->nextIndex = NoPosition;
    if (this->currentIndex != NoPosition) {
        this->changed.Publish(Change::PrepareNextTrack);
    }
    this->changed.Publish(Change::EntriesChanged);
    return MC_OK;
}

mc_result PlaybackQueue::Move(const mc_play_queue& snapshot, size_t from, size_t to) {
    auto editor = this->Edit();
    if (!this->IsCurrent(snapshot)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    return editor.Move(from, to) ? MC_OK : MC_ERROR_NOT_FOUND;
}

mc_result PlaybackQueue::Remove(const mc_play_queue& snapshot, size_t index) {
    auto editor = this->Edit();
    if (!this->IsCurrent(snapshot)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    return editor.Delete(index) ? MC_OK : MC_ERROR_NOT_FOUND;
}

bool PlaybackQueue::TrackLibraryAvailable() const {
    std::lock_guard lock(this->mutex);
    return !this->trackLibrary || this->trackLibrary->Matches(this->trackLibrary->Service().get());
}

bool PlaybackQueue::IsCurrent(const mc_play_queue& queue) const {
    return !queue.lifetime.owner_before(this->session) && !this->session.owner_before(queue.lifetime) &&
        queue.queueVersion == this->queueVersion && this->TrackLibraryAvailable();
}

mc_result PlaybackQueue::Insert(
    const library::Library::Shared& trackLibrary, std::span<const int64_t> ids, mc_playback_track_action action) {
    if (!trackLibrary || !trackLibrary->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    auto editor = this->Edit();
    if (!trackLibrary->Matches(trackLibrary->Service().get()) || !this->TrackLibraryAvailable()) {
        return MC_ERROR_NOT_FOUND;
    }
    if (ids.empty()) {
        return MC_OK;
    }

    if (this->trackLibrary && !this->trackLibrary->SameLibrary(*trackLibrary)) {
        return MC_ERROR_LIBRARY_MISMATCH;
    }

    size_t first = this->trackIds.size();
    if (action == MC_PLAYBACK_TRACK_PREPEND) {
        first = 0;
    }
    else if (action == MC_PLAYBACK_TRACK_PLAY_NEXT && this->currentIndex < this->trackIds.size()) {
        first = this->currentIndex + 1;
    }
    editor.Insert(ids, first);
    if (!this->trackLibrary) {
        this->SetOrigin(trackLibrary);
    }
    return MC_OK;
}

std::vector<int64_t> PlaybackQueue::Ids() const {
    std::lock_guard lock(this->mutex);
    return this->trackIds;
}

/* callers hold the queue lock while installing trackIds and choosing the new playing position. */
void PlaybackQueue::Install(std::span<const int64_t> ids, library::Library::Shared trackLibrary) {
    this->trackIds.assign(ids.begin(), ids.end());
    const bool wasShuffled = !this->originalIndices.empty();
    this->originalIndices.clear();
    this->currentIndex = this->nextIndex = NoPosition;
    this->SetOrigin(ids.empty() ? nullptr : std::move(trackLibrary));
    AdvanceQueueVersion();
    if (wasShuffled) {
        this->changed.Publish(Change::ShuffleChanged);
    }
}

void PlaybackQueue::ToggleShuffle() {
    std::lock_guard lock(this->mutex);
    if (this->trackIds.empty()) {
        return;
    }

    std::vector<int64_t> reordered(this->trackIds.size());
    if (this->originalIndices.empty()) {
        this->originalIndices.resize(this->trackIds.size());
        std::iota(this->originalIndices.begin(), this->originalIndices.end(), size_t { 0 });
        std::mt19937 random(std::random_device {}());
        auto first = this->originalIndices.begin();
        if (this->currentIndex < this->trackIds.size()) {
            /* move the playing occurrence, even if the same track appears elsewhere. */
            std::swap(*first, this->originalIndices[this->currentIndex]);
            this->currentIndex = 0;
            ++first;
        }
        std::shuffle(first, this->originalIndices.end(), random);
        for (size_t i = 0; i < this->trackIds.size(); ++i) {
            reordered[i] = this->trackIds[this->originalIndices[i]];
        }
    }
    else {
        for (size_t i = 0; i < this->trackIds.size(); ++i) {
            reordered[this->originalIndices[i]] = this->trackIds[i];
        }
        if (this->currentIndex < this->trackIds.size()) {
            this->currentIndex = this->originalIndices[this->currentIndex];
        }
        this->originalIndices.clear();
    }
    this->trackIds.swap(reordered);
    this->nextIndex = NoPosition;
    AdvanceQueueVersion();
    this->changed.Publish(Change::PrepareNextTrack);
    this->changed.Publish(Change::ShuffleChanged);
    this->changed.Publish(Change::EntriesChanged);
}

bool PlaybackQueue::IsShuffled() const {
    std::lock_guard lock(this->mutex);
    return !this->originalIndices.empty();
}

size_t PlaybackQueue::Count() const {
    std::lock_guard lock(this->mutex);
    return this->trackIds.size();
}

PlaybackQueue::Editor::Editor(PlaybackQueue& queue)
: queue(queue)
, lock(queue.mutex)
, initialIndex(queue.currentIndex) {
}

PlaybackQueue::Editor::~Editor() {
    if (this->firstChanged != NoPosition) {
        if (this->queue.trackIds.empty()) {
            this->queue.SetOrigin(nullptr);
        }
        this->queue.AdvanceQueueVersion(this->firstChanged);
        if (this->initialIndex != this->queue.currentIndex || this->nextTrackInvalidated) {
            this->queue.nextIndex = NoPosition;
            this->queue.changed.Publish(Change::NextEntryChanged);
        }
        this->queue.changed.Publish(Change::EntriesChanged);
    }
}

void PlaybackQueue::Editor::Insert(std::span<const int64_t> ids, size_t index) {
    if (ids.empty()) {
        return;
    }
    index = std::min(index, this->queue.trackIds.size());
    if (!this->queue.originalIndices.empty()) {
        const auto original = index == this->queue.trackIds.size() ? index : this->queue.originalIndices[index];
        this->queue.trackIds.reserve(this->queue.trackIds.size() + ids.size());
        this->queue.originalIndices.reserve(this->queue.trackIds.size() + ids.size());
        for (auto& index : this->queue.originalIndices) {
            if (index >= original) {
                index += ids.size();
            }
        }
        this->queue.originalIndices.insert(this->queue.originalIndices.begin() + index, ids.size(), 0);
        std::iota(this->queue.originalIndices.begin() + index, this->queue.originalIndices.begin() + index + ids.size(), original);
    }
    this->queue.trackIds.insert(this->queue.trackIds.begin() + index, ids.begin(), ids.end());
    if (this->queue.currentIndex < RestartFromBeginning && index <= this->queue.currentIndex) {
        this->queue.currentIndex += ids.size();
    }
    else if (index == this->queue.currentIndex + 1) {
        this->nextTrackInvalidated = true;
    }
    this->firstChanged = std::min(this->firstChanged, index);
}

bool PlaybackQueue::Editor::Move(size_t from, size_t to) {
    if (from < this->queue.trackIds.size() && to < this->queue.trackIds.size() && from != to) {
        const auto moveEntry = [from, to](auto& values) {
            const auto first = std::min(from, to);
            const auto last = std::max(from, to);
            std::rotate(
                values.begin() + first, values.begin() + (from < to ? first + 1 : last), values.begin() + last + 1);
        };
        moveEntry(this->queue.trackIds);
        if (!this->queue.originalIndices.empty()) {
            moveEntry(this->queue.originalIndices);
        }
        if (this->queue.currentIndex == from) {
            this->queue.currentIndex = to;
        }
        else if (from < this->queue.currentIndex && this->queue.currentIndex <= to) {
            --this->queue.currentIndex;
        }
        else if (to <= this->queue.currentIndex && this->queue.currentIndex < from) {
            ++this->queue.currentIndex;
        }
        this->nextTrackInvalidated = true;
        this->firstChanged = std::min({ this->firstChanged, from, to });
        return true;
    }
    return false;
}

bool PlaybackQueue::Editor::Delete(size_t index) {
    if (index < this->queue.trackIds.size()) {
        if (!this->queue.originalIndices.empty()) {
            const auto removed = this->queue.originalIndices[index];
            this->queue.originalIndices.erase(this->queue.originalIndices.begin() + index);
            for (auto& original : this->queue.originalIndices) {
                if (original > removed) {
                    --original;
                }
            }
        }
        this->queue.trackIds.erase(this->queue.trackIds.begin() + index);
        this->firstChanged = std::min(this->firstChanged, index);
        if (this->queue.trackIds.empty()) {
            this->queue.currentIndex = NoPosition;
        }
        else if (index == this->queue.currentIndex) {
            this->queue.currentIndex = RestartFromBeginning;
        }
        else if (index == this->queue.currentIndex + 1) {
            this->nextTrackInvalidated = true;
        }
        else if (this->queue.currentIndex < RestartFromBeginning && index < this->queue.currentIndex) {
            --this->queue.currentIndex;
        }
        return true;
    }
    return false;
}

void PlaybackQueue::Clear() {
    Edit().Clear();
}

void PlaybackQueue::Editor::Clear() {
    this->queue.ClearMetadata();
    this->queue.trackIds.clear();
    this->queue.originalIndices.clear();
    this->queue.currentIndex = NoPosition;
    this->nextTrackInvalidated = true;
    this->firstChanged = 0;
}

size_t PlaybackQueue::CurrentIndex() const {
    std::lock_guard lock(this->mutex);
    return this->currentIndex;
}

static size_t nextQueueIndex(size_t index, size_t count, RepeatMode repeat) {
    if (!count) {
        return SIZE_MAX;
    }
    if (index >= count) {
        return 0;
    }
    if (repeat == RepeatMode::Track) {
        return index;
    }
    if (index + 1 < count) {
        return index + 1;
    }
    return repeat == RepeatMode::List ? 0 : SIZE_MAX;
}

std::optional<size_t> PlaybackQueue::PrepareNextEntry(RepeatMode repeatMode) {
    std::lock_guard lock(this->mutex);
    const auto target = nextQueueIndex(this->currentIndex, this->trackIds.size(), repeatMode);
    if (this->currentIndex == RestartFromBeginning) {
        this->currentIndex = NoPosition;
    }
    else if (target != NoPosition && target == this->nextIndex && repeatMode != RepeatMode::Track) {
        return {};
    }
    this->nextIndex = target;
    return target;
}

size_t PlaybackQueue::NextIndex(RepeatMode repeat) const {
    std::lock_guard lock(this->mutex);
    return nextQueueIndex(this->currentIndex, this->trackIds.size(), repeat == RepeatMode::List ? repeat : RepeatMode::None);
}

size_t PlaybackQueue::PreviousIndex(RepeatMode repeat) const {
    std::lock_guard lock(this->mutex);
    if (this->currentIndex >= this->trackIds.size()) {
        return NoPosition;
    }
    if (this->currentIndex > 0) {
        return this->currentIndex - 1;
    }
    return repeat == RepeatMode::List ? this->trackIds.size() - 1 : NoPosition;
}

std::optional<PlaybackQueue::PlayingEntry> PlaybackQueue::ConfirmStream(
    const std::string& uri, const std::optional<api::Track>& playing) {
    std::unique_lock lock(this->mutex);
    const auto current = this->currentIndex;
    const auto next = this->nextIndex;
    const auto expected = this->queueVersion;
    const auto library = this->trackLibrary ? this->trackLibrary->Service() : nullptr;
    lock.unlock();

    /* Stream events carry a URI. Match the prepared successor before falling back to the
    current occurrence. Metadata I/O can overlap an edit, so verify both positions afterward. */
    for (auto index : { next, current }) {
        if (index == NoPosition) {
            continue;
        }
        auto track = FindTrack(index, playing, expected);
        if (!track || library->GetResourceLocator().GetTrackUri(track->Id(), std::string(track->Filename())) != uri) {
            continue;
        }
        lock.lock();
        if (expected != this->queueVersion || current != this->currentIndex || next != this->nextIndex) {
            return {};
        }
        if (index == next) {
            this->currentIndex = next;
            this->nextIndex = NoPosition;
        }
        return PlayingEntry { index, *track };
    }
    return {};
}

bool PlaybackQueue::StartAt(size_t index, StateVersion expectedQueueVersion, const std::function<bool(LibraryService&)>& start) {
    std::lock_guard lock(this->mutex);
    /* Queries run unlocked. Serialize the transport start and its index commit with queue edits. */
    if (!TrackIdAt(index, expectedQueueVersion) || !start(*this->trackLibrary->Service())) {
        return false;
    }
    this->currentIndex = index;
    this->nextIndex = NoPosition;
    return true;
}

std::optional<StateVersion> PlaybackQueue::RestoreEntries(
    std::span<const int64_t> ids, const library::Library::Shared& source)
{
    std::lock_guard lock(this->mutex);
    if (!source || !source->Matches(source->Service().get())) {
        return {};
    }
    Install(ids, source);
    ClearMetadata();
    this->changed.Publish(Change::EntriesChanged);
    return this->queueVersion;
}

library::Library::Shared PlaybackQueue::TrackLibrary() const {
    std::lock_guard lock(this->mutex);
    return this->trackLibrary;
}

void PlaybackQueue::SetOrigin(library::Library::Shared source) {
    if (this->trackLibrary && source && this->trackLibrary->SameLibrary(*source)) {
        return;
    }
    this->ObserveIndexer(source ? source->Service()->Indexer() : nullptr);
    this->ClearMetadata();
    this->trackLibrary = std::move(source);
}

bool PlaybackQueue::IsPreparedIndex(size_t index) const {
    std::lock_guard lock(this->mutex);
    return index == this->nextIndex;
}

std::optional<int64_t> PlaybackQueue::TrackIdAt(size_t index, std::optional<StateVersion> expectedQueueVersion) const {
    if ((expectedQueueVersion && *expectedQueueVersion != this->queueVersion) || index >= this->trackIds.size() || !TrackLibraryAvailable() ||
        this->trackLibrary->Service()->GetConnectionState() != LibraryService::ConnectionState::Connected)
    {
        return {};
    }
    return this->trackIds[index];
}

mc_result PlaybackQueue::ValidateIndex(const mc_play_queue& snapshot, size_t index) const {
    std::lock_guard lock(this->mutex);
    if (!IsCurrent(snapshot)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    return snapshot.tracks && index < snapshot.tracks->ids.size() ? MC_OK : MC_ERROR_NOT_FOUND;
}

mc_result PlaybackQueue::ReplaceForPlayback(
    std::span<const int64_t> ids, const library::Library::Shared& library, StateVersion& newQueueVersion) {
    if (!library || !library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    std::lock_guard lock(this->mutex);
    if (!library->Matches(library->Service().get())) {
        return MC_ERROR_NOT_FOUND;
    }
    Install(ids, library);
    newQueueVersion = this->queueVersion;
    ClearMetadata();
    return MC_OK;
}

void PlaybackQueue::CancelNextEntry() {
    std::lock_guard lock(this->mutex);
    this->nextIndex = NoPosition;
}

void PlaybackQueue::ObserveIndexer(Indexer* indexer) {
    this->indexFinished.Reset();
    this->indexCancelled.Reset();
    if (indexer) {
        /* switching sources disconnects these callbacks under the queue lock.
        a worker must never wait for that lock while disconnect waits for it. */
        auto invalidate = [this](int) {
            this->metadataInvalidated = true;
        };
        this->indexFinished = indexer->Finished.Subscribe(invalidate);
        this->indexCancelled = indexer->Cancelled.Subscribe(invalidate);
    }
}

static size_t timeoutMs() {
    return static_cast<size_t>(std::max<int64_t>(
        1, Settings::ForComponent(components::Settings)->GetInt(keys::PlaybackTrackQueryTimeoutMs, 30000)));
}

void PlaybackQueue::ProcessMessage(runtime::IMessage&) {
    CancelTrackLookup();
    musik::debug::warning("PlaybackQueue", "playback metadata request timed out");
}

void PlaybackQueue::ClearMetadata() {
    std::lock_guard lock(this->mutex);
    /* a scan finishing must not discard a user's pending Play. that read may
    finish with its captured metadata; edits and Stop cancel playback intent. */
    this->metadataInvalidated = false;
    this->recentTracks.clear();
}

/* Keep the previous, current and prefetched tracks available for remote navigation. */
void PlaybackQueue::RememberTrack(const api::Track& track) {
    this->recentTracks.push_front(track);
    if (this->recentTracks.size() > 3) {
        this->recentTracks.pop_back();
    }
}

void PlaybackQueue::CancelTrackLookup() {
    std::lock_guard lock(this->mutex);
    this->pendingMetadata.reset();
    this->pendingStart = NoPosition;
    this->messageQueue.Remove(this, MetadataTimeout);
}

bool PlaybackQueue::HasPendingStart() const {
    std::lock_guard lock(this->mutex);
    return this->pendingStart != NoPosition;
}

void PlaybackQueue::ResolveTrack(size_t index, const std::optional<api::Track>& playing, TrackReady ready,
    std::function<void()> onMiss, std::optional<StateVersion> expectedQueueVersion) {
    const auto requestVersion = expectedQueueVersion ? *expectedQueueVersion : this->QueueVersion();
    CancelTrackLookup();
    {
        std::lock_guard lock(this->mutex);
        /* a stream can still need the snapshot it started with. expire cached
        metadata before a new lookup, not while confirming an open stream. */
        if (this->metadataInvalidated.exchange(false)) {
            this->recentTracks.clear();
        }
    }
    if (auto track = FindTrack(index, playing, requestVersion)) {
        ready(*track, requestVersion);
        return;
    }
    std::unique_lock lock(this->mutex);
    const auto library = this->trackLibrary;
    const auto id = TrackIdAt(index, requestVersion);
    if (!id) {
        return;
    }
    this->messageQueue.Post(Message::Create(this, MetadataTimeout), timeoutMs());
    this->pendingStart = onMiss ? index : NoPosition;
    this->pendingMetadata = std::make_shared<TrackReady>(std::move(ready));
    std::weak_ptr<TrackReady> pending = this->pendingMetadata;
    lock.unlock();
    if (onMiss) {
        onMiss();
    }
    auto query = std::make_shared<TrackMetadataQuery>(*id);
    /* only the owner may claim the callback. stop, edits and shutdown can
    still cancel a result that has already arrived on a library worker. */
    auto deliver = [this, id = *id, pending, query] {
        const auto resume = pending.lock();
        if (!resume) {
            return;
        }
        std::unique_lock lock(this->mutex);
        if (this->pendingMetadata != resume) {
            return;
        }
        this->CancelTrackLookup();
        if (!this->TrackLibraryAvailable()) {
            return;
        }
        const auto track = query->GetStatus() == db::IQuery::Finished ? query->Result() : std::nullopt;
        if (!track || track->Id() != id) {
            musik::debug::warning("PlaybackQueue", "could not load playback metadata");
            return;
        }
        this->RememberTrack(*track);
        const auto version = this->queueVersion;
        lock.unlock();
        (*resume)(*track, version);
    };
    if (!library->Enqueue(query, [session = this->session, deliver = std::move(deliver)](auto) mutable {
            if (auto events = session.lock()) {
                events->Post(std::move(deliver));
            }
        }))
    {
        CancelTrackLookup();
        musik::debug::warning("PlaybackQueue", "could not submit playback metadata request");
    }
}

std::optional<api::Track> PlaybackQueue::FindTrack(
    size_t index, const std::optional<api::Track>& playing, std::optional<StateVersion> expectedQueueVersion) {
    std::lock_guard lock(this->mutex);
    const auto id = TrackIdAt(index, expectedQueueVersion);
    if (!id) {
        return {};
    }
    for (const auto& track : this->recentTracks) {
        if (track.Id() == *id) {
            return track;
        }
    }
    if (playing && playing->Id() == *id) {
        return playing;
    }
    return {};
}
