#include "PlaybackQueue.h"
#include <musikcore/api-impl/common/error.h>
#include <musikcore/api-impl/sdk/library-handles.h>
#include <musikcore/api-impl/sdk/playback-handles.h>
#include <common/runtime/Message.h>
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
    ObserveIndexer(selectedLibrary->Indexer());
    messageQueue.Register(this);
}

PlaybackQueue::~PlaybackQueue() {
    Shutdown();
}

void PlaybackQueue::Shutdown() {
    ObserveIndexer(nullptr);
    CancelTrackLookup();
    messageQueue.Unregister(this);
}

/* A pending playback command refers to the row order before this edit. */
void PlaybackQueue::AdvanceRevision() {
    ++revision;
    CancelTrackLookup();
}

uint64_t PlaybackQueue::Revision() const {
    std::lock_guard lock(mutex);
    return revision;
}

mc_result PlaybackQueue::Snapshot(mc_play_queue& queue, const std::optional<api::TrackView>& playing) {
    std::lock_guard lock(mutex);
    queue.lifetime = session;
    queue.revision = revision;
    if (!this->TrackLibraryAvailable()) {
        return MC_OK;
    }

    auto tracks = std::make_shared<TrackResultData>();
    tracks->ids = rows;
    tracks->library = this->trackLibrary;
    if (!tracks->library && !tracks->ids.empty()) {
        tracks->library = CaptureLibraryView();
    }
    queue.tracks = std::move(tracks);
    const auto row = currentRow;
    if (row < queue.tracks->ids.size()) {
        queue.retainedRow = row;
    }
    if (playing && row < queue.tracks->ids.size() && queue.tracks->ids[row] == playing->Id()) {
        queue.currentRow = row;
    }
    queue.shuffled = !originalRows.empty();
    return MC_OK;
}

mc_result PlaybackQueue::Replace(const TrackResultData& result, const std::optional<api::TrackView>& playing) {
    if (!result.library || !result.library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }

    std::lock_guard lock(mutex);
    if (!result.library->Matches(selectedLibrary.get())) {
        return MC_ERROR_NOT_FOUND;
    }

    /* keep the active transport when loading a different queue. */
    Install(result.ids, result.library);
    ClearMetadata();

    if (playing) {
        const auto found = std::find(rows.begin(), rows.end(), playing->Id());
        currentRow = found == rows.end() ? NoPosition : static_cast<size_t>(found - rows.begin());
        changed.Publish(Change::PrepareNextTrack);
    }

    changed.Publish(Change::RowsEdited);
    return MC_OK;
}

mc_result PlaybackQueue::HotSwap(
    const TrackResultData& result, size_t row, const std::optional<api::TrackView>& playing) {
    if (!result.library || !result.library->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }

    std::lock_guard lock(mutex);
    if (row >= result.ids.size() || !result.library->Matches(selectedLibrary.get())) {
        return MC_ERROR_NOT_FOUND;
    }

    Install(result.ids, result.library);
    if (playing) {
        const auto id = playing->Id();
        if (rows[row] == id) {
            currentRow = row;
        }
        else {
            /* a hot swap historically chooses the last match when the row hint misses. */
            const auto found = std::find(rows.rbegin(), rows.rend(), id);
            if (found != rows.rend()) {
                currentRow = static_cast<size_t>(found.base() - rows.begin() - 1);
            }
        }
    }
    nextRow = NoPosition;
    if (currentRow != NoPosition) {
        changed.Publish(Change::PrepareNextTrack);
    }
    changed.Publish(Change::RowsEdited);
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
    std::lock_guard lock(mutex);
    return !trackLibrary || trackLibrary->Matches(selectedLibrary.get());
}

bool PlaybackQueue::IsCurrent(const mc_play_queue& queue) const {
    return !queue.lifetime.owner_before(session) && !session.owner_before(queue.lifetime) &&
        queue.revision == revision && this->TrackLibraryAvailable();
}

mc_result PlaybackQueue::Insert(
    const library::LibraryView::Shared& trackLibrary, std::span<const int64_t> ids, mc_playback_track_action action) {
    if (!trackLibrary || !trackLibrary->Service()) {
        return MC_ERROR_UNSUPPORTED;
    }
    auto editor = this->Edit();
    if (!trackLibrary->Matches(selectedLibrary.get()) || !this->TrackLibraryAvailable()) {
        return MC_ERROR_NOT_FOUND;
    }
    if (ids.empty()) {
        return MC_OK;
    }

    size_t first = rows.size();
    if (action == MC_PLAYBACK_TRACK_PREPEND) {
        first = 0;
    }
    else if (action == MC_PLAYBACK_TRACK_PLAY_NEXT && currentRow < rows.size()) {
        first = currentRow + 1;
    }
    editor.Insert(ids, first);
    this->trackLibrary = trackLibrary;
    return MC_OK;
}

std::vector<int64_t> PlaybackQueue::Ids() const {
    std::lock_guard lock(mutex);
    return rows;
}

/* callers hold the queue lock while installing rows and choosing the new playing position. */
void PlaybackQueue::Install(std::span<const int64_t> ids, library::LibraryView::Shared trackLibrary) {
    rows.assign(ids.begin(), ids.end());
    const bool wasShuffled = !originalRows.empty();
    originalRows.clear();
    currentRow = nextRow = NoPosition;
    this->trackLibrary = std::move(trackLibrary);
    AdvanceRevision();
    if (wasShuffled) {
        changed.Publish(Change::ShuffleChanged);
    }
}

void PlaybackQueue::ToggleShuffle() {
    std::lock_guard lock(mutex);
    if (rows.empty()) {
        return;
    }

    std::vector<int64_t> reordered(rows.size());
    if (originalRows.empty()) {
        originalRows.resize(rows.size());
        std::iota(originalRows.begin(), originalRows.end(), size_t { 0 });
        std::mt19937 random(std::random_device {}());
        std::shuffle(originalRows.begin(), originalRows.end(), random);
        for (size_t i = 0; i < rows.size(); ++i) {
            reordered[i] = rows[originalRows[i]];
        }
        if (currentRow < rows.size()) {
            currentRow = std::find(originalRows.begin(), originalRows.end(), currentRow) - originalRows.begin();
        }
    }
    else {
        for (size_t i = 0; i < rows.size(); ++i) {
            reordered[originalRows[i]] = rows[i];
        }
        if (currentRow < rows.size()) {
            currentRow = originalRows[currentRow];
        }
        originalRows.clear();
    }
    rows.swap(reordered);
    nextRow = NoPosition;
    AdvanceRevision();
    changed.Publish(Change::PrepareNextTrack);
    changed.Publish(Change::ShuffleChanged);
    changed.Publish(Change::RowsEdited);
}

bool PlaybackQueue::IsShuffled() const {
    std::lock_guard lock(mutex);
    return !this->originalRows.empty();
}

size_t PlaybackQueue::Count() const {
    std::lock_guard lock(mutex);
    return rows.size();
}

PlaybackQueue::Editor::Editor(PlaybackQueue& queue)
: queue(queue)
, lock(queue.mutex)
, initialRow(queue.currentRow) {
}

PlaybackQueue::Editor::~Editor() {
    if (this->edited) {
        queue.AdvanceRevision();
        if (initialRow != queue.currentRow || nextTrackInvalidated) {
            queue.nextRow = NoPosition;
            queue.changed.Publish(Change::NextRowEdited);
        }
        queue.changed.Publish(Change::RowsEdited);
    }
}

void PlaybackQueue::Editor::Insert(std::span<const int64_t> ids, size_t row) {
    if (ids.empty()) {
        return;
    }
    row = std::min(row, queue.rows.size());
    if (!queue.originalRows.empty()) {
        const auto original = row == queue.rows.size() ? row : queue.originalRows[row];
        queue.rows.reserve(queue.rows.size() + ids.size());
        queue.originalRows.reserve(queue.rows.size() + ids.size());
        for (auto& index : queue.originalRows) {
            if (index >= original) {
                index += ids.size();
            }
        }
        queue.originalRows.insert(queue.originalRows.begin() + row, ids.size(), 0);
        std::iota(queue.originalRows.begin() + row, queue.originalRows.begin() + row + ids.size(), original);
    }
    queue.rows.insert(queue.rows.begin() + row, ids.begin(), ids.end());
    if (queue.currentRow < RestartFromBeginning && row <= queue.currentRow) {
        queue.currentRow += ids.size();
    }
    else if (row == queue.currentRow + 1) {
        nextTrackInvalidated = true;
    }
    edited = true;
}

bool PlaybackQueue::Editor::Swap(size_t index1, size_t index2) {
    if (index1 < queue.rows.size() && index2 < queue.rows.size() && index1 != index2) {
        std::swap(queue.rows[index1], queue.rows[index2]);
        if (!queue.originalRows.empty()) {
            std::swap(queue.originalRows[index1], queue.originalRows[index2]);
        }
        nextTrackInvalidated = true;
        this->edited = true;
        if (index1 == queue.currentRow) {
            queue.currentRow = index2;
            this->nextTrackInvalidated = true;
        }
        else if (index2 == queue.currentRow) {
            queue.currentRow = index1;
            this->nextTrackInvalidated = true;
        }

        return true;
    }
    return false;
}

bool PlaybackQueue::Editor::Move(size_t from, size_t to) {
    if (from < queue.rows.size() && to < queue.rows.size() && from != to) {
        const auto moveRow = [from, to](auto& values) {
            const auto first = std::min(from, to);
            const auto last = std::max(from, to);
            std::rotate(
                values.begin() + first, values.begin() + (from < to ? first + 1 : last), values.begin() + last + 1);
        };
        moveRow(queue.rows);
        if (!queue.originalRows.empty()) {
            moveRow(queue.originalRows);
        }
        if (queue.currentRow == from) {
            queue.currentRow = to;
        }
        else if (from < queue.currentRow && queue.currentRow <= to) {
            --queue.currentRow;
        }
        else if (to <= queue.currentRow && queue.currentRow < from) {
            ++queue.currentRow;
        }
        nextTrackInvalidated = true;
        edited = true;
        return true;
    }
    return false;
}

bool PlaybackQueue::Editor::Delete(size_t index) {
    if (index < queue.rows.size()) {
        if (!queue.originalRows.empty()) {
            const auto removed = queue.originalRows[index];
            queue.originalRows.erase(queue.originalRows.begin() + index);
            for (auto& original : queue.originalRows) {
                if (original > removed) {
                    --original;
                }
            }
        }
        queue.rows.erase(queue.rows.begin() + index);
        this->edited = true;
        if (queue.rows.empty()) {
            queue.currentRow = NoPosition;
        }
        else if (index == queue.currentRow) {
            queue.currentRow = RestartFromBeginning;
        }
        else if (index == queue.currentRow + 1) {
            this->nextTrackInvalidated = true;
        }
        else if (queue.currentRow < RestartFromBeginning && index < queue.currentRow) {
            --queue.currentRow;
        }
        return true;
    }
    return false;
}

void PlaybackQueue::Editor::Add(int64_t id) {
    Insert({ &id, 1 }, queue.rows.size());
}

void PlaybackQueue::Editor::Clear() {
    queue.ClearMetadata();
    queue.rows.clear();
    queue.originalRows.clear();
    queue.trackLibrary.reset();
    queue.currentRow = NoPosition;
    this->nextTrackInvalidated = true;
    this->edited = true;
}

size_t PlaybackQueue::CurrentRow() const {
    std::lock_guard lock(mutex);
    return currentRow;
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
    std::lock_guard lock(mutex);
    const auto target = nextQueueRow(currentRow, rows.size(), repeatMode);
    if (currentRow == RestartFromBeginning) {
        currentRow = NoPosition;
    }
    else if (target != NoPosition && target == nextRow && repeatMode != RepeatMode::Track) {
        return {};
    }
    nextRow = target;
    return target;
}

size_t PlaybackQueue::NextRow(RepeatMode repeat) const {
    std::lock_guard lock(mutex);
    return nextQueueRow(currentRow, rows.size(), repeat == RepeatMode::List ? repeat : RepeatMode::None);
}

size_t PlaybackQueue::PreviousRow(RepeatMode repeat) const {
    std::lock_guard lock(mutex);
    if (currentRow >= rows.size()) {
        return NoPosition;
    }
    if (currentRow > 0) {
        return currentRow - 1;
    }
    return repeat == RepeatMode::List ? rows.size() - 1 : NoPosition;
}

std::optional<PlaybackQueue::PlayingRow> PlaybackQueue::ConfirmStream(
    const std::string& uri, const std::optional<api::TrackView>& playing) {
    std::unique_lock lock(mutex);
    const auto current = currentRow;
    const auto next = nextRow;
    const auto expected = revision;
    const auto library = selectedLibrary;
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
        if (expected != revision || current != currentRow || next != nextRow) {
            return {};
        }
        if (row == next) {
            currentRow = next;
            nextRow = NoPosition;
        }
        return PlayingRow { row, *track };
    }
    return {};
}

bool PlaybackQueue::StartRow(size_t row, uint64_t expectedRevision, const std::function<bool(LibraryService&)>& start) {
    std::lock_guard lock(mutex);
    /* Queries run unlocked. Serialize the transport start and its row commit with queue edits. */
    if (!TrackIdAt(row, expectedRevision) || !start(*selectedLibrary)) {
        return false;
    }
    currentRow = row;
    nextRow = NoPosition;
    return true;
}

std::optional<uint64_t> PlaybackQueue::RestoreRows(std::span<const int64_t> ids, uint64_t expectedRevision) {
    std::lock_guard lock(mutex);
    if (revision != expectedRevision) {
        return {};
    }
    Install(ids, {});
    ClearMetadata();
    changed.Publish(Change::RowsEdited);
    return revision;
}

library::LibraryView::Shared PlaybackQueue::CaptureLibraryView() const {
    library::LibraryView::Shared trackLibrary;
    ffi::exception_barrier(nullptr, [&] {
        trackLibrary = ffi::CreateLibraryView(selectedLibrary);
        return MC_OK;
    });
    return trackLibrary;
}

LibraryService::Shared PlaybackQueue::SelectedLibrary() const {
    std::lock_guard lock(mutex);
    return selectedLibrary;
}

library::LibraryView::Shared PlaybackQueue::TrackLibrary() const {
    std::lock_guard lock(mutex);
    return trackLibrary ? trackLibrary : CaptureLibraryView();
}

void PlaybackQueue::SelectLibrary(LibraryService::Shared library) {
    ObserveIndexer(nullptr);
    {
        std::lock_guard lock(mutex);
        Install({}, {});
        selectedLibrary = library;
        ClearMetadata();
    }
    ObserveIndexer(library->Indexer());
}

bool PlaybackQueue::IsPreparedRow(size_t row) const {
    std::lock_guard lock(mutex);
    return row == nextRow;
}

std::optional<int64_t> PlaybackQueue::TrackIdAt(size_t index, std::optional<uint64_t> expectedRevision) const {
    if ((expectedRevision && *expectedRevision != revision) || index >= rows.size() || !TrackLibraryAvailable() ||
        selectedLibrary->GetConnectionState() != LibraryService::ConnectionState::Connected)
    {
        return {};
    }
    return rows[index];
}

mc_result PlaybackQueue::ValidateRow(const mc_play_queue& snapshot, size_t row) const {
    std::lock_guard lock(mutex);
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
    std::lock_guard lock(mutex);
    if (!library->Matches(selectedLibrary.get())) {
        return MC_ERROR_NOT_FOUND;
    }
    Install(ids, library);
    newRevision = revision;
    ClearMetadata();
    return MC_OK;
}

void PlaybackQueue::CancelNextRow() {
    std::lock_guard lock(mutex);
    nextRow = NoPosition;
}

void PlaybackQueue::ObserveIndexer(Indexer* indexer) {
    indexFinished.Reset();
    indexCancelled.Reset();
    if (indexer) {
        /* A cancelled scan may already have committed new metadata. */
        auto invalidate = [this](int) {
            ClearMetadata();
        };
        indexFinished = indexer->Finished.Subscribe(invalidate);
        indexCancelled = indexer->Cancelled.Subscribe(invalidate);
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
    std::lock_guard lock(mutex);
    ++metadataGeneration;
    recentTracks.clear();
}

/* Keep the previous, current and prefetched tracks available for remote navigation. */
void PlaybackQueue::RememberTrack(const api::TrackView& track) {
    recentTracks.push_front(track);
    if (recentTracks.size() > 3) {
        recentTracks.pop_back();
    }
}

void PlaybackQueue::CancelTrackLookup() {
    std::lock_guard lock(mutex);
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
    std::unique_lock lock(mutex);
    const auto library = selectedLibrary;
    const auto id = TrackIdAt(index, requestRevision);
    if (!id || library->GetType() == LibraryService::Type::Local) {
        return;
    }
    messageQueue.Post(Message::Create(this, MetadataTimeout), timeoutMs());
    pendingMetadata = std::make_shared<TrackReady>(std::move(ready));
    std::weak_ptr<TrackReady> pending = pendingMetadata;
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
                std::unique_lock lock(mutex);
                if (pendingMetadata != resume) {
                    return;
                }
                pendingMetadata.reset();
                messageQueue.Remove(this, MetadataTimeout);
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
    std::unique_lock lock(mutex);
    const auto id = TrackIdAt(index, expectedRevision);
    if (!id) {
        return {};
    }
    for (const auto& track : recentTracks) {
        if (track.Id() == *id) {
            return track;
        }
    }
    if (playing && playing->Id() == *id) {
        return playing;
    }
    /* remote metadata is loaded by ResolveTrack(), never by a UI-side getter. */
    const auto library = selectedLibrary;
    if (library->GetType() == LibraryService::Type::Remote) {
        return {};
    }
    const auto generation = metadataGeneration;
    const auto readRevision = revision;
    lock.unlock();
    auto query = std::make_shared<TrackMetadataQuery>(*id);
    library->EnqueueAndWait(query, timeoutMs());
    lock.lock();
    if (readRevision != revision || generation != metadataGeneration || query->GetStatus() != db::IQuery::Finished ||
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
