#pragma once

#include <musikcore/playback.h>
#include <musikcore/library.hpp>
#include <musikcore/subscriptions.hpp>
#include <musikcore/audio/PlaybackTypes.h>
#include <optional>
#include <deque>
#include <musikcore/common/runtime/IMessageQueue.h>
#include <musikcore/library/LibraryView.h>
#include <mutex>
#include <span>
#include <vector>

struct TrackResultData;
enum class QueueEdit;

namespace musik { namespace core { namespace audio {
    /* keeps the upcoming tracks in order and remembers which row is playing, even when the same
    track appears twice. use the queue to edit rows or choose the next row after a shuffle or repeat.
    the playback service listens for changes and handles the audio. */
    class PlaybackQueue : private runtime::IMessageTarget {
    public:
        static constexpr size_t NoPosition = SIZE_MAX;
        static constexpr size_t RestartFromBeginning = SIZE_MAX - 1;

        /* use one editor for a group of changes, such as clearing the queue and adding the rows
        from a saved session. it holds the queue lock and reports the edit when it goes out of scope. */
        class Editor {
        public:
            explicit Editor(PlaybackQueue& queue);
            ~Editor();
            Editor(const Editor&) = delete;
            Editor& operator=(const Editor&) = delete;

            void Insert(std::span<const int64_t> ids, size_t row);
            bool Swap(size_t first, size_t second);
            bool Move(size_t from, size_t to);
            bool Delete(size_t index);
            void Add(int64_t id);
            void Clear();

        private:
            PlaybackQueue& queue;
            std::unique_lock<std::recursive_mutex> lock;
            const size_t initialRow;
            bool nextTrackInvalidated = false;
            bool edited = false;
        };

        Editor Edit() { return Editor(*this); }
        std::vector<int64_t> Ids() const;
        size_t Count() const;
        size_t CurrentRow() const;
        bool IsShuffled() const;
        void ToggleShuffle();

        mc_result Snapshot(mc_play_queue& snapshot, const std::optional<api::TrackView>& playing);
        mc_result Replace(const TrackResultData& result, const std::optional<api::TrackView>& playing);
        mc_result HotSwap(const TrackResultData& result, size_t row, const std::optional<api::TrackView>& playing);
        mc_result ApplyEdit(QueueEdit edit, const mc_play_queue* snapshot, size_t from, size_t to);
        mc_result Insert(const library::LibraryView::Shared& trackLibrary, std::span<const int64_t> ids,
            mc_playback_track_action action);

        enum class Change { RowsEdited, NextRowEdited, PrepareNextTrack, ShuffleChanged };

        PlaybackQueue(
            LibraryService::Shared library, std::weak_ptr<const void> session, runtime::IMessageQueue& messages);
        ~PlaybackQueue() override;
        void Shutdown();

        /* FindTrack checks the cache and can read a local row immediately. ResolveTrack also
        fetches remote metadata and calls ready if the row still belongs to this queue. */
        using TrackReady = std::function<void(const api::TrackView&)>;
        std::optional<api::TrackView> FindTrack(
            size_t index, const std::optional<api::TrackView>& playing, std::optional<uint64_t> expectedRevision = {});
        void ResolveTrack(size_t index, const std::optional<api::TrackView>& playing, TrackReady ready,
            std::function<void()> onRemoteMiss = {}, std::optional<uint64_t> expectedRevision = {});
        void CancelTrackLookup();

        struct PlayingRow {
            size_t row;
            api::TrackView track;
        };
        std::optional<PlayingRow> ConfirmStream(const std::string& uri, const std::optional<api::TrackView>& playing);

        api::Subscriptions<Change>::Connection Subscribe(std::function<void(Change)> callback) {
            return changed.Subscribe(std::move(callback));
        }

        LibraryService::Shared SelectedLibrary() const;
        void SelectLibrary(LibraryService::Shared library);
        library::LibraryView::Shared TrackLibrary() const;
        bool TrackLibraryAvailable() const;
        uint64_t Revision() const;
        bool IsPreparedRow(size_t row) const;
        mc_result ValidateRow(const mc_play_queue& snapshot, size_t row) const;
        mc_result ReplaceForPlayback(
            std::span<const int64_t> ids, const library::LibraryView::Shared& library, uint64_t& newRevision);
        void CancelNextRow();

        std::optional<size_t> PrepareNextRow(RepeatMode repeat);
        size_t NextRow(RepeatMode repeat) const;
        size_t PreviousRow(RepeatMode repeat) const;
        bool StartRow(size_t row, uint64_t expectedRevision, const std::function<bool(LibraryService&)>& start);
        std::optional<uint64_t> RestoreRows(std::span<const int64_t> ids, uint64_t expectedRevision);

    private:
        /* Called with the queue locked so the caller can also capture the matching library. */
        std::optional<int64_t> TrackIdAt(size_t index, std::optional<uint64_t> expectedRevision) const;
        void AdvanceRevision();
        void ObserveIndexer(Indexer* indexer);
        void ProcessMessage(runtime::IMessage& message) override;
        void ClearMetadata();
        void RememberTrack(const api::TrackView& track);
        static constexpr int MetadataTimeout = 1;

        library::LibraryView::Shared CaptureLibraryView() const;
        void Install(std::span<const int64_t> ids, library::LibraryView::Shared trackLibrary);
        bool IsCurrent(const mc_play_queue& snapshot) const;

        LibraryService::Shared selectedLibrary;
        const std::weak_ptr<const void> session;
        api::Subscriptions<Change> changed;
        mutable std::recursive_mutex mutex;
        std::vector<int64_t> rows;
        /* Original row for each shuffled occurrence, including duplicates. */
        std::vector<size_t> originalRows;
        uint64_t revision = 0;
        library::LibraryView::Shared trackLibrary;
        size_t currentRow = NoPosition;
        size_t nextRow = NoPosition;

        runtime::IMessageQueue& messageQueue;
        std::deque<api::TrackView> recentTracks;
        /* An indexer update can invalidate metadata without changing the queue order. */
        uint64_t metadataGeneration = 0;
        std::shared_ptr<TrackReady> pendingMetadata;
        api::Subscriptions<int>::Connection indexFinished;
        api::Subscriptions<int>::Connection indexCancelled;
    };
}}}
