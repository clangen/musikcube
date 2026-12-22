#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/playback.h>
#include <musikcore/audio/PlaybackTypes.h>
#include <musikcore/library/Library.h>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

struct TrackListData;

namespace musik { namespace core { namespace audio {
    class PlaybackEvents;

    /* the cursor follows one occurrence through edits, even when several
    entries refer to the same track. playback can outlive that occurrence. */
    class PlaybackQueue {
    public:
        static constexpr size_t NoPosition = SIZE_MAX;

        struct Entry {
            int64_t id = 0;
            library::Library::Shared library;
            /* unresolved saved entries retain their database UUID. */
            std::string uuid;
            uint64_t token = 0;
        };

        struct Change {
            enum Kind { Order, Membership, Availability, Shuffle, Reset, Replace };
            Kind kind;
            bool shuffleChanged;

            static bool SourcesChanged(Kind kind) {
                return kind == Membership || kind == Reset || kind == Replace;
            }
        };

        PlaybackQueue(std::weak_ptr<PlaybackEvents> session, std::function<void(Change)> changed);

        std::vector<Entry> Entries() const;
        std::vector<library::Library::Shared> Sources() const;
        std::optional<Entry> EntryAt(size_t index, std::optional<StateVersion> version = {}) const;
        library::Library::Shared LibraryAt(size_t index) const;
        uint64_t TokenAt(size_t index) const;
        size_t IndexOf(uint64_t token, size_t hint = NoPosition) const;
        bool Available(size_t index) const;
        size_t Count() const;
        size_t CurrentIndex() const;
        bool IsShuffled() const;
        StateVersion QueueVersion() const;

        mc_result Snapshot(mc_play_queue& snapshot, uint64_t playingToken);
        mc_result ValidateIndex(const mc_play_queue& snapshot, size_t index) const;
        mc_result Replace(const TrackListData& tracks, const Entry* playing, std::optional<size_t> hint = {});
        mc_result ReplaceForPlayback(const TrackListData& tracks, StateVersion& version);
        mc_result Move(const mc_play_queue& snapshot, size_t from, size_t to);
        mc_result Remove(const mc_play_queue& snapshot, size_t index);
        mc_result Insert(const TrackListData& tracks, mc_playback_track_action action);
        void Clear();
        void ToggleShuffle();

        void RestoreEntries(std::vector<Entry> entries);
        bool BindSaved(const library::Library::Shared& library,
            const std::unordered_set<int64_t>* visible = nullptr, uint64_t* resume = nullptr);
        void RefreshAvailability();

        size_t NextIndexFrom(size_t index, RepeatMode repeat) const;
        size_t NextIndex(RepeatMode repeat) const;
        size_t PreviousIndex(RepeatMode repeat) const;
        bool Start(uint64_t token, size_t hint, const std::function<void()>& start);
        void Select(uint64_t token, size_t hint);

    private:
        struct Source {
            library::Library::Shared library;
            StateVersion connection;
        };

        bool IsCurrent(const mc_play_queue& snapshot) const;
        size_t Find(uint64_t token, size_t hint) const;
        void Install(std::vector<Entry> rows, size_t current = NoPosition);
        StateVersion Commit(std::unique_lock<std::mutex>& lock, Change::Kind kind);
        void Compact(const std::function<bool(const Entry&)>& remove, uint64_t* resume = nullptr);

        const std::weak_ptr<PlaybackEvents> session;
        const std::function<void(Change)> changed;
        mutable std::mutex mutex;
        std::vector<Entry> entries;
        std::vector<Source> sources;
        uint64_t lastToken = 0;
        /* edits invalidate the shared snapshot. existing readers keep their copy. */
        std::shared_ptr<const TrackListData> cachedTrackList;
        std::vector<size_t> originalIndices;
        StateVersion queueVersion = StateVersion::FromValue(1);
        size_t currentIndex = NoPosition;
    };
} } }
