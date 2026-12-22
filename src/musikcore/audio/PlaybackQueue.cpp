#include "PlaybackQueue.h"
#include <musikcore/api-impl/sdk/play-queue.h>
#include <musikcore/library/TrackListData.h>
#include <algorithm>
#include <numeric>
#include <random>
#include <unordered_set>

using namespace musik::core;
using namespace musik::core::audio;

PlaybackQueue::PlaybackQueue(std::weak_ptr<PlaybackEvents> session, std::function<void(Change)> changed)
: session(std::move(session))
, changed(std::move(changed)) {
}

StateVersion PlaybackQueue::Commit(std::unique_lock<std::mutex>& lock, Change::Kind kind) {
    /* replacing the queue also turns shuffle off. report both effects in one edit. */
    const bool reset = kind == Change::Reset || kind == Change::Replace || this->entries.empty();
    const bool shuffleChanged = kind == Change::Shuffle || (reset && !this->originalIndices.empty());
    if (reset) {
        this->originalIndices.clear();
    }
    if (Change::SourcesChanged(kind)) {
        this->sources.clear();
        /* During a database switch the old and new handles can share a
        service. Keep both until the retired database has been removed. */
        for (const auto& row : this->entries) {
            if (row.library && std::none_of(this->sources.begin(), this->sources.end(), [&](const Source& source) {
                    return source.library->SameLibrary(*row.library);
                }))
            {
                this->sources.push_back({
                    .library = row.library,
                    .connection = row.library->ConnectionVersion(),
                });
            }
        }
    }
    this->queueVersion.Advance();
    this->cachedTrackList.reset();
    const auto version = this->queueVersion;
    lock.unlock();
    this->changed(Change {
        .kind = kind,
        .shuffleChanged = shuffleChanged,
    });
    return version;
}

StateVersion PlaybackQueue::QueueVersion() const {
    std::lock_guard lock(this->mutex);
    return this->queueVersion;
}

std::vector<PlaybackQueue::Entry> PlaybackQueue::Entries() const {
    std::lock_guard lock(this->mutex);
    return this->entries;
}

std::vector<library::Library::Shared> PlaybackQueue::Sources() const {
    std::lock_guard lock(this->mutex);
    std::vector<library::Library::Shared> result;
    result.reserve(this->sources.size());
    for (const auto& source : this->sources) {
        result.push_back(source.library);
    }
    return result;
}

library::Library::Shared PlaybackQueue::LibraryAt(size_t index) const {
    std::lock_guard lock(this->mutex);
    return index < this->entries.size() ? this->entries[index].library : nullptr;
}

uint64_t PlaybackQueue::TokenAt(size_t index) const {
    std::lock_guard lock(this->mutex);
    return index < this->entries.size() ? this->entries[index].token : 0;
}

size_t PlaybackQueue::Find(uint64_t token, size_t hint) const {
    if (!token) {
        return NoPosition;
    }
    /* only scan when an edit moved the occurrence during a lookup or playback. */
    if (hint < this->entries.size() && this->entries[hint].token == token) {
        return hint;
    }
    const auto found = std::find_if(this->entries.begin(), this->entries.end(), [token](const Entry& row) {
        return row.token == token;
    });
    return found == this->entries.end() ? NoPosition : static_cast<size_t>(found - this->entries.begin());
}

size_t PlaybackQueue::IndexOf(uint64_t token, size_t hint) const {
    std::lock_guard lock(this->mutex);
    return this->Find(token, hint);
}

std::optional<PlaybackQueue::Entry> PlaybackQueue::EntryAt(size_t index, std::optional<StateVersion> version) const {
    std::lock_guard lock(this->mutex);
    if (index >= this->entries.size() || (version && *version != this->queueVersion)) {
        return {};
    }
    return this->entries[index];
}

static bool available(const PlaybackQueue::Entry& entry) {
    return entry.library && entry.library->Matches(entry.library->Service().get());
}

bool PlaybackQueue::Available(size_t index) const {
    std::lock_guard lock(this->mutex);
    return index < this->entries.size() && available(this->entries[index]);
}

bool PlaybackQueue::Start(uint64_t token, size_t hint, const std::function<void()>& start) {
    std::lock_guard lock(this->mutex);
    /* an explicit replacement can detach a pending start. deleting the
    requested occurrence instead cancels the start. */
    const auto index = this->Find(token, hint);
    if (token && (index == NoPosition || !available(this->entries[index]))) {
        return false;
    }
    start();
    this->currentIndex = index;
    return true;
}

void PlaybackQueue::Select(uint64_t token, size_t hint) {
    std::lock_guard lock(this->mutex);
    this->currentIndex = this->Find(token, hint);
}

mc_result PlaybackQueue::Snapshot(mc_play_queue& queue, uint64_t playingToken) {
    std::lock_guard lock(this->mutex);
    queue.lifetime = this->session;
    queue.queueVersion = this->queueVersion;

    /* keep restored rows in place while their libraries connect. expose zero
    for an unresolved id so callers cannot look it up in the wrong library. */
    if (!this->cachedTrackList) {
        std::vector<int64_t> ids;
        std::vector<TrackListData::LibraryPtr> libraries;
        ids.reserve(this->entries.size());
        libraries.reserve(this->entries.size());
        for (const auto& row : this->entries) {
            ids.push_back(row.library ? row.id : 0);
            libraries.push_back(row.library);
        }
        this->cachedTrackList = std::make_shared<TrackListData>(std::move(ids), std::move(libraries));
    }
    queue.tracks = this->cachedTrackList;
    const auto index = this->currentIndex;
    queue.currentIndex = NoPosition;
    if (index < this->entries.size() && this->entries[index].token == playingToken) {
        queue.currentIndex = index;
    }
    queue.retainedIndex = index;
    queue.shuffled = !this->originalIndices.empty();
    return MC_OK;
}

static mc_result makeEntries(const TrackListData& list, std::vector<PlaybackQueue::Entry>& rows) {
    if (list.readDisplayPage) {
        return MC_ERROR_NOT_FOUND;
    }
    rows.reserve(list.Size());
    library::Library::Shared previous;
    for (size_t i = 0; i < list.Size(); ++i) {
        auto library = list.LibraryAt(i);
        if (!library || list.ids[i] <= 0) {
            return MC_ERROR_NOT_FOUND;
        }
        if (library != previous) {
            if (!library->Service()) {
                return MC_ERROR_UNSUPPORTED;
            }
            if (!library->Matches(library->Service().get())) {
                return MC_ERROR_NOT_FOUND;
            }
            previous = library;
        }
        rows.push_back(PlaybackQueue::Entry {
            .id = list.ids[i],
            .library = std::move(library),
            .uuid = {},
        });
    }
    return MC_OK;
}

mc_result PlaybackQueue::Replace(const TrackListData& tracks, const Entry* playing, std::optional<size_t> hint) {
    if (hint && *hint >= tracks.Size()) {
        return MC_ERROR_NOT_FOUND;
    }
    std::vector<Entry> rows;
    const auto status = makeEntries(tracks, rows);
    if (status != MC_OK) {
        return status;
    }
    size_t current = NoPosition;
    if (playing) {
        const auto matches = [&](const Entry& row) {
            return row.id == playing->id && row.library->SameLibrary(*playing->library);
        };
        if (hint && matches(rows[*hint])) {
            current = *hint;
        }
        else if (const auto found = std::find_if(rows.begin(), rows.end(), matches); found != rows.end()) {
            current = static_cast<size_t>(found - rows.begin());
        }
    }
    std::unique_lock lock(this->mutex);
    this->Install(std::move(rows), current);
    this->Commit(lock, Change::Replace);
    return MC_OK;
}

void PlaybackQueue::Install(std::vector<Entry> rows, size_t current) {
    for (auto& row : rows) {
        row.token = ++this->lastToken;
    }
    this->entries.swap(rows);
    this->currentIndex = current;
}

void PlaybackQueue::RestoreEntries(std::vector<Entry> rows) {
    std::unique_lock lock(this->mutex);
    this->Install(std::move(rows));
    this->Commit(lock, Change::Reset);
}

void PlaybackQueue::Clear() {
    this->RestoreEntries({});
}

bool PlaybackQueue::IsCurrent(const mc_play_queue& queue) const {
    return !queue.lifetime.owner_before(this->session) && !this->session.owner_before(queue.lifetime) &&
        queue.queueVersion == this->queueVersion;
}

mc_result PlaybackQueue::Insert(const TrackListData& tracks, mc_playback_track_action action) {
    std::vector<Entry> rows;
    const auto status = makeEntries(tracks, rows);
    if (status != MC_OK || rows.empty()) {
        return status;
    }
    std::unique_lock lock(this->mutex);
    size_t first = this->entries.size();
    if (action == MC_PLAYBACK_TRACK_PREPEND) {
        first = 0;
    }
    else if (action == MC_PLAYBACK_TRACK_PLAY_NEXT && this->currentIndex < this->entries.size()) {
        first = this->currentIndex + 1;
    }
    if (!this->originalIndices.empty()) {
        const auto original = first == this->entries.size() ? first : this->originalIndices[first];
        this->entries.reserve(this->entries.size() + rows.size());
        this->originalIndices.reserve(this->entries.size() + rows.size());
        for (auto& originalIndex : this->originalIndices) {
            if (originalIndex >= original) {
                originalIndex += rows.size();
            }
        }
        this->originalIndices.insert(this->originalIndices.begin() + first, rows.size(), 0);
        std::iota(this->originalIndices.begin() + first, this->originalIndices.begin() + first + rows.size(), original);
    }
    for (auto& row : rows) {
        row.token = ++this->lastToken;
    }
    this->entries.insert(
        this->entries.begin() + first, std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
    if (this->currentIndex < NoPosition && first <= this->currentIndex) {
        this->currentIndex += rows.size();
    }
    this->Commit(lock, Change::Membership);
    return MC_OK;
}

mc_result PlaybackQueue::Move(const mc_play_queue& snapshot, size_t from, size_t to) {
    std::unique_lock lock(this->mutex);
    if (!this->IsCurrent(snapshot)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    if (from < this->entries.size() && to < this->entries.size() && from != to) {
        const auto moveEntry = [from, to](auto& values) {
            const auto first = std::min(from, to);
            const auto last = std::max(from, to);
            std::rotate(
                values.begin() + first, values.begin() + (from < to ? first + 1 : last), values.begin() + last + 1);
        };
        moveEntry(this->entries);
        if (!this->originalIndices.empty()) {
            moveEntry(this->originalIndices);
        }
        if (this->currentIndex == from) {
            this->currentIndex = to;
        }
        else if (from < this->currentIndex && this->currentIndex <= to) {
            --this->currentIndex;
        }
        else if (to <= this->currentIndex && this->currentIndex < from) {
            ++this->currentIndex;
        }
        this->Commit(lock, Change::Order);
        return MC_OK;
    }
    return MC_ERROR_NOT_FOUND;
}

mc_result PlaybackQueue::Remove(const mc_play_queue& snapshot, size_t index) {
    std::unique_lock lock(this->mutex);
    if (!this->IsCurrent(snapshot)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    if (index < this->entries.size()) {
        if (this->originalIndices.size() > 1) {
            const auto removed = this->originalIndices[index];
            this->originalIndices.erase(this->originalIndices.begin() + index);
            for (auto& original : this->originalIndices) {
                if (original > removed) {
                    --original;
                }
            }
        }
        this->entries.erase(this->entries.begin() + index);
        if (index == this->currentIndex) {
            this->currentIndex = NoPosition;
        }
        else if (this->currentIndex != NoPosition && index < this->currentIndex) {
            --this->currentIndex;
        }
        this->Commit(lock, Change::Membership);
        return MC_OK;
    }
    return MC_ERROR_NOT_FOUND;
}

void PlaybackQueue::ToggleShuffle() {
    std::unique_lock lock(this->mutex);
    if (this->entries.empty()) {
        return;
    }

    std::vector<Entry> reordered(this->entries.size());
    if (this->originalIndices.empty()) {
        this->originalIndices.resize(this->entries.size());
        std::iota(this->originalIndices.begin(), this->originalIndices.end(), size_t { 0 });
        std::mt19937 random(std::random_device {}());
        auto first = this->originalIndices.begin();
        if (this->currentIndex < this->entries.size()) {
            /* move the playing occurrence, even if the same track appears elsewhere. */
            std::swap(*first, this->originalIndices[this->currentIndex]);
            this->currentIndex = 0;
            ++first;
        }
        std::shuffle(first, this->originalIndices.end(), random);
        for (size_t i = 0; i < this->entries.size(); ++i) {
            reordered[i] = std::move(this->entries[this->originalIndices[i]]);
        }
    }
    else {
        for (size_t i = 0; i < this->entries.size(); ++i) {
            reordered[this->originalIndices[i]] = std::move(this->entries[i]);
        }
        if (this->currentIndex < this->entries.size()) {
            this->currentIndex = this->originalIndices[this->currentIndex];
        }
        this->originalIndices.clear();
    }
    this->entries.swap(reordered);
    this->Commit(lock, Change::Shuffle);
}

bool PlaybackQueue::IsShuffled() const {
    std::lock_guard lock(this->mutex);
    return !this->originalIndices.empty();
}

size_t PlaybackQueue::Count() const {
    std::lock_guard lock(this->mutex);
    return this->entries.size();
}

size_t PlaybackQueue::CurrentIndex() const {
    std::lock_guard lock(this->mutex);
    return this->currentIndex;
}

size_t PlaybackQueue::NextIndexFrom(size_t index, RepeatMode repeat) const {
    std::lock_guard lock(this->mutex);
    const auto count = this->entries.size();
    if (repeat == RepeatMode::Track && index < count && available(this->entries[index])) {
        return index;
    }
    auto candidate = index < count ? index + 1 : 0;
    for (size_t visited = 0; visited < count; ++visited) {
        if (candidate == count) {
            if (repeat != RepeatMode::List) {
                break;
            }
            candidate = 0;
        }
        if (available(this->entries[candidate])) {
            return candidate;
        }
        ++candidate;
    }
    return NoPosition;
}

size_t PlaybackQueue::NextIndex(RepeatMode repeat) const {
    return NextIndexFrom(this->CurrentIndex(), repeat == RepeatMode::List ? repeat : RepeatMode::None);
}

size_t PlaybackQueue::PreviousIndex(RepeatMode repeat) const {
    std::lock_guard lock(this->mutex);
    const auto count = this->entries.size();
    auto candidate = this->currentIndex;
    if (candidate >= count) {
        return NoPosition;
    }
    for (size_t visited = 0; visited < count; ++visited) {
        if (!candidate) {
            if (repeat != RepeatMode::List) {
                break;
            }
            candidate = count;
        }
        if (available(this->entries[--candidate])) {
            return candidate;
        }
    }
    return NoPosition;
}

bool PlaybackQueue::BindSaved(const library::Library::Shared& source,
    const std::unordered_set<int64_t>* visible, uint64_t* resume)
{
    if (!source->Matches(source->Service().get())) {
        return false;
    }
    std::unique_lock lock(this->mutex);
    bool bound = false;
    bool missing = false;
    for (auto& row : this->entries) {
        if (!row.library && row.uuid == source->Uuid()) {
            if (visible && !visible->contains(row.id)) {
                missing = true;
                continue;
            }
            row.library = source;
            row.uuid.clear();
            bound = true;
        }
    }
    if (missing) {
        this->Compact([&](const Entry& row) {
            return !row.library && row.uuid == source->Uuid();
        }, resume);
    }
    if (bound || missing) {
        this->Commit(lock, Change::Membership);
    }
    return true;
}

void PlaybackQueue::RefreshAvailability() {
    std::unique_lock lock(this->mutex);
    bool changed = false;
    std::vector<library::Library::Shared> retired;
    /* A normal reconnect changes availability for a whole library. Only a
    different database behind the same connection requires removing rows. */
    for (auto& source : this->sources) {
        const auto connection = source.library->ConnectionVersion();
        if (source.library->IsRetired()) {
            retired.push_back(source.library);
        }
        else if (source.connection != connection) {
            source.connection = connection;
            changed = true;
        }
    }
    if (!retired.empty()) {
        this->Compact([&](const Entry& row) {
            return row.library && std::any_of(retired.begin(), retired.end(), [&](const auto& library) {
                return row.library->SameLibrary(*library);
            });
        });
        this->Commit(lock, Change::Membership);
    }
    else if (changed) {
        this->Commit(lock, Change::Availability);
    }
}

/* Remove rows in one pass, keeping the cursor and the unshuffled order
attached to the surviving occurrences. The caller holds the queue lock. */
void PlaybackQueue::Compact(const std::function<bool(const Entry&)>& remove, uint64_t* resume) {
    size_t successor = NoPosition;
    std::vector<size_t> ranks(this->originalIndices.size());
    size_t kept = 0;
    auto current = this->currentIndex;
    for (size_t i = 0; i < this->entries.size(); ++i) {
        auto& row = this->entries[i];
        const bool drop = remove(row);
        if (i == this->currentIndex) {
            current = drop ? NoPosition : kept;
        }
        if (drop) {
            if (resume && row.token == *resume) {
                successor = kept;
            }
            continue;
        }
        if (!ranks.empty()) {
            const auto original = this->originalIndices[i];
            ranks[original] = 1;
            this->originalIndices[kept] = original;
        }
        if (kept != i) {
            this->entries[kept] = std::move(row);
        }
        ++kept;
    }
    this->entries.resize(kept);
    if (successor != NoPosition) {
        *resume = successor < kept ? this->entries[successor].token : 0;
    }
    if (kept && !ranks.empty()) {
        this->originalIndices.resize(kept);
        std::partial_sum(ranks.begin(), ranks.end(), ranks.begin());
        for (auto& original : this->originalIndices) {
            original = ranks[original] - 1;
        }
    }
    this->currentIndex = current;
}

mc_result PlaybackQueue::ValidateIndex(const mc_play_queue& snapshot, size_t index) const {
    std::lock_guard lock(this->mutex);
    if (!IsCurrent(snapshot)) {
        return MC_ERROR_STALE_SNAPSHOT;
    }
    return index < this->entries.size() && available(this->entries[index]) ? MC_OK : MC_ERROR_NOT_FOUND;
}

mc_result PlaybackQueue::ReplaceForPlayback(const TrackListData& tracks, StateVersion& newQueueVersion) {
    std::vector<Entry> rows;
    const auto status = makeEntries(tracks, rows);
    if (status != MC_OK) {
        return status;
    }
    std::unique_lock lock(this->mutex);
    this->Install(std::move(rows));
    newQueueVersion = this->Commit(lock, Change::Reset);
    return MC_OK;
}
