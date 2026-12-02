#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/playback.h>
#include <musikcore/library.hpp>
#include <musikcore/subscriptions.hpp>
#include <musikcore/audio/PlaybackTypes.h>
#include <optional>
#include <deque>
#include <musikcore/message.hpp>
#include <musikcore/library/Library.h>
#include <mutex>
#include <span>
#include <vector>

struct TrackListData;

namespace musik { namespace core { namespace audio {
    /* keeps the upcoming tracks in order and remembers which index is playing, even when the same
    track appears twice. use the queue to edit entries or choose the next index after a shuffle or repeat.
    the playback service listens for changes and handles the audio. */
    class PlaybackQueue : private runtime::IMessageTarget {
    public:
        static constexpr size_t NoPosition = SIZE_MAX;
        static constexpr size_t RestartFromBeginning = SIZE_MAX - 1;

        void Clear();
        std::vector<int64_t> Ids() const;
        size_t Count() const;
        size_t CurrentIndex() const;
        bool IsShuffled() const;
        void ToggleShuffle();

        mc_result Snapshot(mc_play_queue& snapshot, const std::optional<api::Track>& playing);
        mc_result Replace(const TrackListData& result, const std::optional<api::Track>& playing);
        mc_result HotSwap(const TrackListData& result, size_t index, const std::optional<api::Track>& playing);
        mc_result Move(const mc_play_queue& snapshot, size_t from, size_t to);
        mc_result Remove(const mc_play_queue& snapshot, size_t index);
        mc_result Insert(const library::Library::Shared& trackLibrary, std::span<const int64_t> ids,
            mc_playback_track_action action);

        enum class Change { EntriesChanged, NextEntryChanged, PrepareNextTrack, ShuffleChanged };

        PlaybackQueue(
            LibraryService::Shared library, std::weak_ptr<const void> session, runtime::IMessageQueue& messages);
        ~PlaybackQueue() override;
        void Shutdown();

        /* `FindTrack()` only returns already loaded metadata. `ResolveTrack()` reads missing
        local or remote metadata asynchronously and calls ready while the index is still valid. */
        using TrackReady = std::function<void(const api::Track&)>;
        std::optional<api::Track> FindTrack(
            size_t index, const std::optional<api::Track>& playing, std::optional<StateVersion> expectedQueueVersion = {});
        void ResolveTrack(size_t index, const std::optional<api::Track>& playing, TrackReady ready,
            std::function<void()> onMiss = {}, std::optional<StateVersion> expectedQueueVersion = {});
        void CancelTrackLookup();

        struct PlayingEntry {
            size_t index;
            api::Track track;
        };
        std::optional<PlayingEntry> ConfirmStream(const std::string& uri, const std::optional<api::Track>& playing);

        api::Subscriptions<Change>::Connection Subscribe(std::function<void(Change)> callback) {
            return changed.Subscribe(std::move(callback));
        }

        LibraryService::Shared SelectedLibrary() const;
        void SelectLibrary(LibraryService::Shared library);
        library::Library::Shared TrackLibrary();
        bool TrackLibraryAvailable() const;
        StateVersion QueueVersion() const;
        bool IsPreparedIndex(size_t index) const;
        mc_result ValidateIndex(const mc_play_queue& snapshot, size_t index) const;
        mc_result ReplaceForPlayback(
            std::span<const int64_t> ids, const library::Library::Shared& library, StateVersion& newQueueVersion);
        void CancelNextEntry();

        std::optional<size_t> PrepareNextEntry(RepeatMode repeat);
        size_t NextIndex(RepeatMode repeat) const;
        size_t PreviousIndex(RepeatMode repeat) const;
        bool StartAt(size_t index, StateVersion expectedQueueVersion, const std::function<bool(LibraryService&)>& start);
        std::optional<StateVersion> RestoreEntries(std::span<const int64_t> ids, StateVersion expectedQueueVersion);

    private:
        /* use one editor for a group of changes, such as clearing the queue and adding the tracks
        from a saved session. it holds the queue lock and reports the edit when it goes out of scope. */
        class Editor {
        public:
            explicit Editor(PlaybackQueue& queue);
            ~Editor();
            Editor(const Editor&) = delete;
            Editor& operator=(const Editor&) = delete;

            void Insert(std::span<const int64_t> ids, size_t index);
            bool Move(size_t from, size_t to);
            bool Delete(size_t index);
            void Clear();

        private:
            PlaybackQueue& queue;
            std::unique_lock<std::recursive_mutex> lock;
            const size_t initialIndex;
            bool nextTrackInvalidated = false;
            bool edited = false;
        };

        Editor Edit() { return Editor(*this); }

        /* Called with the queue locked so the caller can also capture the matching library. */
        std::optional<int64_t> TrackIdAt(size_t index, std::optional<StateVersion> expectedQueueVersion) const;
        void AdvanceQueueVersion();
        void ObserveIndexer(Indexer* indexer);
        void ProcessMessage(runtime::IMessage& message) override;
        void ClearMetadata();
        void RememberTrack(const api::Track& track);
        static constexpr int MetadataTimeout = 1;

        library::Library::Shared CaptureLibrary() const;
        void Install(std::span<const int64_t> ids, library::Library::Shared trackLibrary);
        bool IsCurrent(const mc_play_queue& snapshot) const;

        LibraryService::Shared selectedLibrary;
        const std::weak_ptr<const void> session;
        api::Subscriptions<Change> changed;
        mutable std::recursive_mutex mutex;
        std::vector<int64_t> trackIds;
        /* snapshots share this read-only list so repeated queue reads don't copy the same
        track IDs. changing the entries or their order clears the cache. existing snapshots
        keep their original list. */
        std::shared_ptr<const TrackListData> cachedTrackList;
        /* Original index for each shuffled occurrence, including duplicates. */
        std::vector<size_t> originalIndices;
        /* advances when the entries or their order change. */
        StateVersion queueVersion = StateVersion::FromValue(1);
        library::Library::Shared trackLibrary;
        size_t currentIndex = NoPosition;
        size_t nextIndex = NoPosition;

        runtime::IMessageQueue& messageQueue;
        std::deque<api::Track> recentTracks;
        std::shared_ptr<TrackReady> pendingMetadata;
        api::Subscriptions<int>::Connection indexFinished;
        api::Subscriptions<int>::Connection indexCancelled;
    };
}}}
