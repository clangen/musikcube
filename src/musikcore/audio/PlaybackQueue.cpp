#include "PlaybackQueue.h"
#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/api-impl/sdk/playback-handles.h>
#include <musikcore/common/runtime/Message.h>
#include <musikcore/debug.h>
#include <musikcore/library/Indexer.h>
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

PlaybackQueue::PlaybackQueue(
    LibraryService::Shared library, std::weak_ptr<const void> session, runtime::IMessageQueue& messages)
: selectedLibrary(std::move(library))
, session(std::move(session))
, messageQueue(messages) {
    ObserveIndexer(this->selectedLibrary->Indexer());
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

/* A pending playback command refers to the row order before this edit. */
void PlaybackQueue::AdvanceRevision() {
    ++this->revision;
    CancelTrackLookup();
}

uint64_t PlaybackQueue::Revision() const {
    std::lock_guard lock(this->mutex);
    return this->revision;
}

mc_result PlaybackQueue::Snapshot(mc_play_queue& queue, const std::optional<api::TrackView>& playing) {
    std::lock_guard lock(this->mutex);
    queue.lifetime = this->session;
    queue.revision = this->revision;
    if (!this->TrackLibraryAvailable()) {
        return MC_OK;
    }

    auto tracks = std::make_shared<TrackResultData>();
    tracks->ids = this->rows;
    tracks->library = this->trackLibrary;
    if (!tracks->library && !tracks->ids.empty()) {
        tracks->library = CaptureLibraryView();
    }
    queue.tracks = std::move(tracks);
    const auto row = this->currentRow;
    if (row < queue.tracks->ids.size()) {
        queue.retainedRow = row;
    }
    if (playing && row < queue.tracks->ids.size() && queue.tracks->ids[row] == playing->Id()) {
        queue.currentRow = row;
    }
    queue.shuffled = !this->originalRows.empty();
    return MC_OK;
}

mc_result PlaybackQueue::Replace(const TrackResultData& result, const std::optional<api::TrackView>& playing) {
    if (!result.library || !result.library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }

    std::lock_guard lock(this->mutex);
    if (!result.library->Matches(this->selectedLibrary.get())) {
        return MC_ERROR_NOT_FOUND;
    }

    /* keep the active transport when loading a different queue. */
    Install(result.ids, result.library);
    ClearMetadata();

    if (playing) {
        const auto found = std::find(this->rows.begin(), this->rows.end(), playing->Id());
        this->currentRow = found == this->rows.end() ? NoPosition : static_cast<size_t>(found - this->rows.begin());
        this->changed.Publish(Change::PrepareNextTrack);
    }

    this->changed.Publish(Change::RowsEdited);
    return MC_OK;
}

mc_result PlaybackQueue::HotSwap(
    const TrackResultData& result, size_t row, const std::optional<api::TrackView>& playing) {
    if (!result.library || !result.library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }

    std::lock_guard lock(this->mutex);
    if (row >= result.ids.size() || !result.library->Matches(this->selectedLibrary.get())) {
        return MC_ERROR_NOT_FOUND;
    }

    Install(result.ids, result.library);
    if (playing) {
        const auto id = playing->Id();
        if (this->rows[row] == id) {
            this->currentRow = row;
        }
        else {
            /* a hot swap historically chooses the last match when the row hint misses. */
            const auto found = std::find(this->rows.rbegin(), this->rows.rend(), id);
            if (found != this->rows.rend()) {
                this->currentRow = static_cast<size_t>(found.base() - this->rows.begin() - 1);
            }
        }
    }
    this->nextRow = NoPosition;
    if (this->currentRow != NoPosition) {
        this->changed.Publish(Change::PrepareNextTrack);
    }
    this->changed.Publish(Change::RowsEdited);
    return MC_OK;
}

mc_result PlaybackQueue::ApplyEdit(QueueEdit edit, const mc_play_queue* queue, size_t from, size_t to) {
    auto editor = this->Edit();
    if (edit == QueueEdit::Clear) {
        editor.Clear();
        return MC_OK;
    }
    if (!this->IsCurrent(*queue)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    const bool changed = edit == QueueEdit::Move ? editor.Move(from, to) : editor.Delete(from);
    return changed ? MC_OK : MC_ERROR_NOT_FOUND;
}

bool PlaybackQueue::TrackLibraryAvailable() const {
    std::lock_guard lock(this->mutex);
    return !this->trackLibrary || this->trackLibrary->Matches(this->selectedLibrary.get());
}

bool PlaybackQueue::IsCurrent(const mc_play_queue& queue) const {
    return !queue.lifetime.owner_before(this->session) && !this->session.owner_before(queue.lifetime) &&
        queue.revision == this->revision && this->TrackLibraryAvailable();
}

mc_result PlaybackQueue::Insert(
    const library::LibraryView::Shared& trackLibrary, std::span<const int64_t> ids, mc_playback_track_action action) {
    if (!trackLibrary || !trackLibrary->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    auto editor = this->Edit();
    if (!trackLibrary->Matches(this->selectedLibrary.get()) || !this->TrackLibraryAvailable()) {
        return MC_ERROR_NOT_FOUND;
    }
    if (ids.empty()) {
        return MC_OK;
    }

    size_t first = this->rows.size();
    if (action == MC_PLAYBACK_TRACK_PREPEND) {
        first = 0;
    }
    else if (action == MC_PLAYBACK_TRACK_PLAY_NEXT && this->currentRow < this->rows.size()) {
        first = this->currentRow + 1;
    }
    editor.Insert(ids, first);
    this->trackLibrary = trackLibrary;
    return MC_OK;
}

std::vector<int64_t> PlaybackQueue::Ids() const {
    std::lock_guard lock(this->mutex);
    return this->rows;
}

/* callers hold the queue lock while installing rows and choosing the new playing position. */
void PlaybackQueue::Install(std::span<const int64_t> ids, library::LibraryView::Shared trackLibrary) {
    this->rows.assign(ids.begin(), ids.end());
    const bool wasShuffled = !this->originalRows.empty();
    this->originalRows.clear();
    this->currentRow = this->nextRow = NoPosition;
    this->trackLibrary = std::move(trackLibrary);
    AdvanceRevision();
    if (wasShuffled) {
        this->changed.Publish(Change::ShuffleChanged);
    }
}

void PlaybackQueue::ToggleShuffle() {
    std::lock_guard lock(this->mutex);
    if (this->rows.empty()) {
        return;
    }

    std::vector<int64_t> reordered(this->rows.size());
    if (this->originalRows.empty()) {
        this->originalRows.resize(this->rows.size());
        std::iota(this->originalRows.begin(), this->originalRows.end(), size_t { 0 });
        std::mt19937 random(std::random_device {}());
        std::shuffle(this->originalRows.begin(), this->originalRows.end(), random);
        for (size_t i = 0; i < this->rows.size(); ++i) {
            reordered[i] = this->rows[this->originalRows[i]];
        }
        if (this->currentRow < this->rows.size()) {
            this->currentRow = std::find(this->originalRows.begin(), this->originalRows.end(), this->currentRow) - this->originalRows.begin();
        }
    }
    else {
        for (size_t i = 0; i < this->rows.size(); ++i) {
            reordered[this->originalRows[i]] = this->rows[i];
        }
        if (this->currentRow < this->rows.size()) {
            this->currentRow = this->originalRows[this->currentRow];
        }
        this->originalRows.clear();
    }
    this->rows.swap(reordered);
    this->nextRow = NoPosition;
    AdvanceRevision();
    this->changed.Publish(Change::PrepareNextTrack);
    this->changed.Publish(Change::ShuffleChanged);
    this->changed.Publish(Change::RowsEdited);
}

bool PlaybackQueue::IsShuffled() const {
    std::lock_guard lock(this->mutex);
    return !this->originalRows.empty();
}

size_t PlaybackQueue::Count() const {
    std::lock_guard lock(this->mutex);
    return this->rows.size();
}

PlaybackQueue::Editor::Editor(PlaybackQueue& queue)
: queue(queue)
, lock(queue.mutex)
, initialRow(queue.currentRow) {
}

PlaybackQueue::Editor::~Editor() {
    if (this->edited) {
        this->queue.AdvanceRevision();
        if (this->initialRow != this->queue.currentRow || this->nextTrackInvalidated) {
            this->queue.nextRow = NoPosition;
            this->queue.changed.Publish(Change::NextRowEdited);
        }
        this->queue.changed.Publish(Change::RowsEdited);
    }
}

void PlaybackQueue::Editor::Insert(std::span<const int64_t> ids, size_t row) {
    if (ids.empty()) {
        return;
    }
    row = std::min(row, this->queue.rows.size());
    if (!this->queue.originalRows.empty()) {
        const auto original = row == this->queue.rows.size() ? row : this->queue.originalRows[row];
        this->queue.rows.reserve(this->queue.rows.size() + ids.size());
        this->queue.originalRows.reserve(this->queue.rows.size() + ids.size());
        for (auto& index : this->queue.originalRows) {
            if (index >= original) {
                index += ids.size();
            }
        }
        this->queue.originalRows.insert(this->queue.originalRows.begin() + row, ids.size(), 0);
        std::iota(this->queue.originalRows.begin() + row, this->queue.originalRows.begin() + row + ids.size(), original);
    }
    this->queue.rows.insert(this->queue.rows.begin() + row, ids.begin(), ids.end());
    if (this->queue.currentRow < RestartFromBeginning && row <= this->queue.currentRow) {
        this->queue.currentRow += ids.size();
    }
    else if (row == this->queue.currentRow + 1) {
        this->nextTrackInvalidated = true;
    }
    this->edited = true;
}

bool PlaybackQueue::Editor::Swap(size_t index1, size_t index2) {
    if (index1 < this->queue.rows.size() && index2 < this->queue.rows.size() && index1 != index2) {
        std::swap(this->queue.rows[index1], this->queue.rows[index2]);
        if (!this->queue.originalRows.empty()) {
            std::swap(this->queue.originalRows[index1], this->queue.originalRows[index2]);
        }
        this->nextTrackInvalidated = true;
        this->edited = true;
        if (index1 == this->queue.currentRow) {
            this->queue.currentRow = index2;
            this->nextTrackInvalidated = true;
        }
        else if (index2 == this->queue.currentRow) {
            this->queue.currentRow = index1;
            this->nextTrackInvalidated = true;
        }

        return true;
    }
    return false;
}

bool PlaybackQueue::Editor::Move(size_t from, size_t to) {
    if (from < this->queue.rows.size() && to < this->queue.rows.size() && from != to) {
        const auto moveRow = [from, to](auto& values) {
            const auto first = std::min(from, to);
            const auto last = std::max(from, to);
            std::rotate(
                values.begin() + first, values.begin() + (from < to ? first + 1 : last), values.begin() + last + 1);
        };
        moveRow(this->queue.rows);
        if (!this->queue.originalRows.empty()) {
            moveRow(this->queue.originalRows);
        }
        if (this->queue.currentRow == from) {
            this->queue.currentRow = to;
        }
        else if (from < this->queue.currentRow && this->queue.currentRow <= to) {
            --this->queue.currentRow;
        }
        else if (to <= this->queue.currentRow && this->queue.currentRow < from) {
            ++this->queue.currentRow;
        }
        this->nextTrackInvalidated = true;
        this->edited = true;
        return true;
    }
    return false;
}

bool PlaybackQueue::Editor::Delete(size_t index) {
    if (index < this->queue.rows.size()) {
        if (!this->queue.originalRows.empty()) {
            const auto removed = this->queue.originalRows[index];
            this->queue.originalRows.erase(this->queue.originalRows.begin() + index);
            for (auto& original : this->queue.originalRows) {
                if (original > removed) {
                    --original;
                }
            }
        }
        this->queue.rows.erase(this->queue.rows.begin() + index);
        this->edited = true;
        if (this->queue.rows.empty()) {
            this->queue.currentRow = NoPosition;
        }
        else if (index == this->queue.currentRow) {
            this->queue.currentRow = RestartFromBeginning;
        }
        else if (index == this->queue.currentRow + 1) {
            this->nextTrackInvalidated = true;
        }
        else if (this->queue.currentRow < RestartFromBeginning && index < this->queue.currentRow) {
            --this->queue.currentRow;
        }
        return true;
    }
    return false;
}

void PlaybackQueue::Editor::Add(int64_t id) {
    Insert({ &id, 1 }, this->queue.rows.size());
}

void PlaybackQueue::Editor::Clear() {
    this->queue.ClearMetadata();
    this->queue.rows.clear();
    this->queue.originalRows.clear();
    this->queue.trackLibrary.reset();
    this->queue.currentRow = NoPosition;
    this->nextTrackInvalidated = true;
    this->edited = true;
}

size_t PlaybackQueue::CurrentRow() const {
    std::lock_guard lock(this->mutex);
    return this->currentRow;
}

static size_t nextQueueRow(size_t row, size_t count, RepeatMode repeat) {
    if (!count) {
        return SIZE_MAX;
    }
    if (row >= count) {
        return 0;
    }
    if (repeat == RepeatMode::Track) {
        return row;
    }
    if (row + 1 < count) {
        return row + 1;
    }
    return repeat == RepeatMode::List ? 0 : SIZE_MAX;
}

std::optional<size_t> PlaybackQueue::PrepareNextRow(RepeatMode repeatMode) {
    std::lock_guard lock(this->mutex);
    const auto target = nextQueueRow(this->currentRow, this->rows.size(), repeatMode);
    if (this->currentRow == RestartFromBeginning) {
        this->currentRow = NoPosition;
    }
    else if (target != NoPosition && target == this->nextRow && repeatMode != RepeatMode::Track) {
        return {};
    }
    this->nextRow = target;
    return target;
}

size_t PlaybackQueue::NextRow(RepeatMode repeat) const {
    std::lock_guard lock(this->mutex);
    return nextQueueRow(this->currentRow, this->rows.size(), repeat == RepeatMode::List ? repeat : RepeatMode::None);
}

size_t PlaybackQueue::PreviousRow(RepeatMode repeat) const {
    std::lock_guard lock(this->mutex);
    if (this->currentRow >= this->rows.size()) {
        return NoPosition;
    }
    if (this->currentRow > 0) {
        return this->currentRow - 1;
    }
    return repeat == RepeatMode::List ? this->rows.size() - 1 : NoPosition;
}

std::optional<PlaybackQueue::PlayingRow> PlaybackQueue::ConfirmStream(
    const std::string& uri, const std::optional<api::TrackView>& playing) {
    std::unique_lock lock(this->mutex);
    const auto current = this->currentRow;
    const auto next = this->nextRow;
    const auto expected = this->revision;
    const auto library = this->selectedLibrary;
    lock.unlock();

    /* Stream events carry a URI. Match the prepared successor before falling back to the
    current occurrence. Metadata I/O can overlap an edit, so verify both positions afterward. */
    for (auto row : { next, current }) {
        if (row == NoPosition) {
            continue;
        }
        auto track = FindTrack(row, playing, expected);
        if (!track || library->GetResourceLocator().GetTrackUri(track->Id(), std::string(track->Filename())) != uri) {
            continue;
        }
        lock.lock();
        if (expected != this->revision || current != this->currentRow || next != this->nextRow) {
            return {};
        }
        if (row == next) {
            this->currentRow = next;
            this->nextRow = NoPosition;
        }
        return PlayingRow { row, *track };
    }
    return {};
}

bool PlaybackQueue::StartRow(size_t row, uint64_t expectedRevision, const std::function<bool(LibraryService&)>& start) {
    std::lock_guard lock(this->mutex);
    /* Queries run unlocked. Serialize the transport start and its row commit with queue edits. */
    if (!TrackIdAt(row, expectedRevision) || !start(*this->selectedLibrary)) {
        return false;
    }
    this->currentRow = row;
    this->nextRow = NoPosition;
    return true;
}

std::optional<uint64_t> PlaybackQueue::RestoreRows(std::span<const int64_t> ids, uint64_t expectedRevision) {
    std::lock_guard lock(this->mutex);
    if (this->revision != expectedRevision) {
        return {};
    }
    Install(ids, {});
    ClearMetadata();
    this->changed.Publish(Change::RowsEdited);
    return this->revision;
}

library::LibraryView::Shared PlaybackQueue::CaptureLibraryView() const {
    library::LibraryView::Shared trackLibrary;
    ffi::exception_barrier(nullptr, [&] {
        trackLibrary = ffi::CreateLibraryView(this->selectedLibrary);
        return MC_OK;
    });
    return trackLibrary;
}

LibraryService::Shared PlaybackQueue::SelectedLibrary() const {
    std::lock_guard lock(this->mutex);
    return this->selectedLibrary;
}

library::LibraryView::Shared PlaybackQueue::TrackLibrary() const {
    std::lock_guard lock(this->mutex);
    return this->trackLibrary ? this->trackLibrary : CaptureLibraryView();
}

void PlaybackQueue::SelectLibrary(LibraryService::Shared library) {
    ObserveIndexer(nullptr);
    {
        std::lock_guard lock(this->mutex);
        Install({}, {});
        this->selectedLibrary = library;
        ClearMetadata();
    }
    ObserveIndexer(library->Indexer());
}

bool PlaybackQueue::IsPreparedRow(size_t row) const {
    std::lock_guard lock(this->mutex);
    return row == this->nextRow;
}

std::optional<int64_t> PlaybackQueue::TrackIdAt(size_t index, std::optional<uint64_t> expectedRevision) const {
    if ((expectedRevision && *expectedRevision != this->revision) || index >= this->rows.size() || !TrackLibraryAvailable() ||
        this->selectedLibrary->GetConnectionState() != LibraryService::ConnectionState::Connected)
    {
        return {};
    }
    return this->rows[index];
}

mc_result PlaybackQueue::ValidateRow(const mc_play_queue& snapshot, size_t row) const {
    std::lock_guard lock(this->mutex);
    if (!IsCurrent(snapshot)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    return snapshot.tracks && row < snapshot.tracks->ids.size() ? MC_OK : MC_ERROR_NOT_FOUND;
}

mc_result PlaybackQueue::ReplaceForPlayback(
    std::span<const int64_t> ids, const library::LibraryView::Shared& library, uint64_t& newRevision) {
    if (!library || !library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    std::lock_guard lock(this->mutex);
    if (!library->Matches(this->selectedLibrary.get())) {
        return MC_ERROR_NOT_FOUND;
    }
    Install(ids, library);
    newRevision = this->revision;
    ClearMetadata();
    return MC_OK;
}

void PlaybackQueue::CancelNextRow() {
    std::lock_guard lock(this->mutex);
    this->nextRow = NoPosition;
}

void PlaybackQueue::ObserveIndexer(Indexer* indexer) {
    this->indexFinished.Reset();
    this->indexCancelled.Reset();
    if (indexer) {
        /* A cancelled scan may already have committed new metadata. */
        auto invalidate = [this](int) {
            ClearMetadata();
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
    musik::debug::warning("PlaybackQueue", "remote playback metadata request timed out");
}

void PlaybackQueue::ClearMetadata() {
    std::lock_guard lock(this->mutex);
    ++this->metadataGeneration;
    this->recentTracks.clear();
}

/* Keep the previous, current and prefetched tracks available for remote navigation. */
void PlaybackQueue::RememberTrack(const api::TrackView& track) {
    this->recentTracks.push_front(track);
    if (this->recentTracks.size() > 3) {
        this->recentTracks.pop_back();
    }
}

void PlaybackQueue::CancelTrackLookup() {
    std::lock_guard lock(this->mutex);
    this->pendingMetadata.reset();
    this->messageQueue.Remove(this, MetadataTimeout);
}

void PlaybackQueue::ResolveTrack(size_t index, const std::optional<api::TrackView>& playing, TrackReady ready,
    std::function<void()> onRemoteMiss, std::optional<uint64_t> expectedRevision) {
    const auto requestRevision = expectedRevision ? *expectedRevision : Revision();
    CancelTrackLookup();
    if (auto track = FindTrack(index, playing, requestRevision)) {
        ready(*track);
        return;
    }
    std::unique_lock lock(this->mutex);
    const auto library = this->selectedLibrary;
    const auto id = TrackIdAt(index, requestRevision);
    if (!id || library->GetType() == LibraryService::Type::Local) {
        return;
    }
    this->messageQueue.Post(Message::Create(this, MetadataTimeout), timeoutMs());
    this->pendingMetadata = std::make_shared<TrackReady>(std::move(ready));
    std::weak_ptr<TrackReady> pending = this->pendingMetadata;
    lock.unlock();
    if (onRemoteMiss) {
        onRemoteMiss();
    }
    auto query = std::make_shared<TrackMetadataQuery>(*id);
    if (library->Enqueue(query,
            [this, id = *id, pending](LibraryService::QueryPtr completed) {
                const auto resume = pending.lock();
                if (!resume) {
                    return;
                }
                std::unique_lock lock(this->mutex);
                if (this->pendingMetadata != resume) {
                    return;
                }
                this->pendingMetadata.reset();
                this->messageQueue.Remove(this, MetadataTimeout);
                if (!TrackLibraryAvailable()) {
                    return;
                }
                const auto query = std::static_pointer_cast<TrackMetadataQuery>(completed);
                const auto track = query->GetStatus() == db::IQuery::Finished ? query->Result() : std::nullopt;
                if (track && track->Id() == id) {
                    RememberTrack(*track);
                    lock.unlock();
                    (*resume)(*track);
                }
                else {
                    musik::debug::warning("PlaybackQueue", "could not load remote playback metadata");
                }
            }) < 0)
    {
        CancelTrackLookup();
        musik::debug::warning("PlaybackQueue", "could not submit remote playback metadata request");
    }
}

std::optional<api::TrackView> PlaybackQueue::FindTrack(
    size_t index, const std::optional<api::TrackView>& playing, std::optional<uint64_t> expectedRevision) {
    std::unique_lock lock(this->mutex);
    const auto id = TrackIdAt(index, expectedRevision);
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
    /* remote metadata is loaded by ResolveTrack(), never by a UI-side getter. */
    const auto library = this->selectedLibrary;
    if (library->GetType() == LibraryService::Type::Remote) {
        return {};
    }
    const auto generation = this->metadataGeneration;
    const auto readRevision = this->revision;
    lock.unlock();
    auto query = std::make_shared<TrackMetadataQuery>(*id);
    library->EnqueueAndWait(query, timeoutMs());
    lock.lock();
    if (readRevision != this->revision || generation != this->metadataGeneration || query->GetStatus() != db::IQuery::Finished ||
        !TrackLibraryAvailable())
    {
        return {};
    }
    auto track = query->Result();
    if (track && track->Id() == *id) {
        RememberTrack(*track);
        return track;
    }
    return {};
}
