#ifndef MUSIKCORE_PLAYBACK_HPP
#define MUSIKCORE_PLAYBACK_HPP

/** @file
 * @brief Control library playback and own snapshots of its queue in C++.
 */

#include <musikcore/playback.h>
#include <musikcore/library.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace musik { namespace core { namespace api {

/** @addtogroup cpp_playback
 * @{
 */

    /**
     * An owned snapshot of the ordered queue. It can be moved. Capture a fresh snapshot after edits
     * before using row positions for another edit.
     */
    class PlayQueue {
    public:
        /**
         * Take ownership of a C queue snapshot.
         *
         * @thread_any
         */
        explicit PlayQueue(mc_play_queue* queue) noexcept : queue(queue) {}
        PlayQueue(const PlayQueue& other) = delete;
        PlayQueue& operator=(const PlayQueue& other) = delete;

        /**
         * Transfer ownership of the snapshot.
         *
         * @thread_any
         */
        PlayQueue(PlayQueue&& other) noexcept = default;

        /**
         * Replace this snapshot with the one moved from the source.
         *
         * @thread_any
         */
        PlayQueue& operator=(PlayQueue&& other) noexcept = default;

        /**
         * Read the ordered library IDs. The snapshot owns the array. A queue from an
         * inaccessible library returns nullptr and a count of zero.
         *
         * @owner_object{ID array (queue snapshot)}
         * @lifetime_owner{ID array}
         *
         * @thread_any
         */
        const int64_t* Ids(size_t& count) const & noexcept {
            return mc_play_queue_get_ids(this->queue.get(), &count);
        }
        const int64_t* Ids(size_t& count) const && = delete;

        /**
         * Count all entries, including tracks without accessible library IDs.
         *
         * @thread_any
         */
        size_t Size() const noexcept {
            return mc_play_queue_get_count(this->queue.get());
        }

        /**
         * Check whether both snapshots describe the same queue revision and destination. A position
         * change alone leaves the entries unchanged.
         *
         * @thread_any
         */
        bool SameEntries(const PlayQueue& previous) const noexcept {
            return mc_play_queue_same_entries(this->queue.get(), previous.queue.get());
        }

        /**
         * Return an owned track list in queue order, or an empty handle if rows are unavailable.
         *
         * @thread_any
         */
        TrackList Tracks() const {
            mc_track_list* tracks = nullptr;
            const auto status = mc_play_queue_get_tracks(this->queue.get(), &tracks);
            if (status != MC_OK && status != MC_ERROR_NOT_FOUND) {
                throw Error(status);
            }
            return TrackList(tracks);
        }

        /**
         * Return the current row, or SIZE_MAX if none is playing.
         *
         * @thread_any
         */
        size_t CurrentIndex() const noexcept { return mc_play_queue_get_current_index(this->queue.get()); }

        /**
         * Return the retained row, including after playback stops, or SIZE_MAX if none exists.
         *
         * @thread_any
         */
        size_t RetainedIndex() const noexcept { return mc_play_queue_get_retained_index(this->queue.get()); }

        /**
         * Read the shuffle setting captured with this queue.
         *
         * @thread_any
         */
        bool IsShuffled() const noexcept { return mc_play_queue_is_shuffled(this->queue.get()); }

    private:
        friend class Playback;

        /* Releases only the captured C snapshot, without changing playback.
           Stateless; copy and move leave no retained state. */
        struct Deleter {
            void operator()(mc_play_queue* queue) const noexcept { mc_play_queue_destroy(&queue); }
        };
        std::unique_ptr<mc_play_queue, Deleter> queue;
    };

    /**
     * An owned handle for the playback session. Use it to control the selected destination and edit
     * its queue. Call from any ordinary thread. A worker may wait for the context dispatcher.
     * Moving transfers ownership. Releasing the handle leaves playback running.
     */
    class Playback {
    public:
        /**
         * Take ownership of a C playback handle.
         *
         * @thread_any
         */
        explicit Playback(mc_playback* handle) noexcept : handle(handle) {}
        Playback(const Playback& other) = delete;
        Playback& operator=(const Playback& other) = delete;

        /**
         * Transfer ownership of the handle.
         *
         * @thread_any
         */
        Playback(Playback&& other) noexcept = default;

        /**
         * Release this handle and take ownership of the source handle.
         *
         * @thread_any
         */
        Playback& operator=(Playback&& other) noexcept = default;

        /**
         * Get the C handle.
         *
         * @owner_object{C handle (wrapper)}
         * @lifetime_owner{C handle}
         *
         * @thread_any
         */
        mc_playback* Get() noexcept { return this->handle.get(); }

        /**
         * Get the C handle for read-only operations.
         *
         * @owner_object{C handle (wrapper)}
         * @lifetime_owner{C handle}
         *
         * @thread_any
         */
        const mc_playback* Get() const noexcept { return this->handle.get(); }

        /**
         * Send a transport command. Pass seconds for position or a fraction from zero to one for
         * volume. Remote success means the command was accepted for sending.
         *
         * @thread_any
         */
        mc_result Control(mc_playback_command command, double value = 0) {
            return mc_playback_control(this->handle.get(), command, value);
        }

        /**
         * Read the selected destination and whether it can accept commands. Throws Error if the
         * status cannot be read.
         *
         * @thread_any
         */
        mc_playback_status Status() const {
            mc_playback_status status = MC_PLAYBACK_STATUS_DEFAULT;
            const auto result = mc_playback_get_status(this->handle.get(), &status);
            if (result != MC_OK) {
                throw Error(result);
            }
            return status;
        }

        /**
         * Read the playback state, position, and volume. Returns std::nullopt when the playback service is
         * unavailable.
         *
         * @thread_any
         */
        std::optional<mc_playback_state> State() const {
            mc_playback_state playbackState = MC_PLAYBACK_STATE_DEFAULT;
            const auto status = mc_playback_get_state(this->handle.get(), &playbackState);
            if (Unavailable(status)) {
                return std::nullopt;
            }
            if (status != MC_OK) throw Error(status);
            return playbackState;
        }

        /**
         * Capture the current queue. Returns std::nullopt when unavailable.
         *
         * @thread_any
         */
        std::optional<PlayQueue> Queue() const {
            mc_play_queue* queue = nullptr;
            const auto status = mc_playback_get_queue(this->handle.get(), &queue);
            if (Unavailable(status)) {
                return std::nullopt;
            }
            if (status != MC_OK) throw Error(status);
            return PlayQueue(queue);
        }

        /**
         * Get an owned reference to the playing or buffering track, or std::nullopt if unavailable.
         *
         * @thread_any
         */
        std::optional<TrackRef> CurrentTrack() const {
            mc_track_ref* track = nullptr;
            const auto status = mc_playback_get_current_track(this->handle.get(), &track);
            if (Unavailable(status)) {
                return std::nullopt;
            }
            if (status != MC_OK) {
                throw Error(status);
            }
            return TrackRef(track);
        }

        /**
         * Copy the loaded metadata for the playing or buffering track, or return std::nullopt if
         * unavailable.
         *
         * @thread_any
         */
        std::optional<Track> CurrentTrackMetadata() const {
            mc_track_page* page = nullptr;
            const auto status = mc_playback_get_current_track_metadata(this->handle.get(), &page);
            if (Unavailable(status)) {
                return std::nullopt;
            }
            if (status != MC_OK) {
                throw Error(status);
            }
            const TrackPage metadata(page);
            return metadata.Track(0);
        }

        /**
         * Receive queue changes on the context dispatcher. Pass nullptr to unsubscribe.
         *
         * @thread_any
         */
        mc_result SetQueueChangedCallback(mc_play_queue_changed_fn callback, void* data = nullptr) {
            return mc_playback_set_queue_changed_callback(this->handle.get(), callback, data);
        }

        /**
         * Receive playback changes on the context dispatcher. An empty filter selects all events. Pass
         * nullptr to unsubscribe.
         *
         * @thread_any
         */
        mc_result SetChangedCallback(mc_playback_changed_fn callback, void* data = nullptr,
            const std::vector<mc_playback_event>& events = {})
        {
            return mc_playback_set_changed_callback(this->handle.get(), callback, data, events.data(), events.size());
        }

        /**
         * Replace the queue and start the track at the zero-based index.
         *
         * @thread_any
         */
        mc_result Play(const TrackList& result, size_t index) {
            return mc_playback_play_result(this->handle.get(), result.Get(), index);
        }

        /**
         * Play a row in a captured queue. A stale snapshot returns MC_ERROR_STALE_SNAPSHOT.
         *
         * @thread_any
         */
        mc_result PlayQueueEntry(const PlayQueue& queue, size_t index) {
            return mc_playback_play_queue_entry(this->handle.get(), queue.queue.get(), index);
        }

        /**
         * Load the ordered tracks without starting playback.
         *
         * @thread_any
         */
        mc_result ReplaceQueue(const TrackList& result) {
            return mc_playback_replace_queue(this->handle.get(), result.Get());
        }

        /**
         * Replace the queue while keeping playback active. The index must identify a row in the new
         * list.
         *
         * @thread_any
         */
        mc_result HotSwapQueue(const TrackList& result, size_t index) {
            return mc_playback_hot_swap_queue(this->handle.get(), result.Get(), index);
        }

        /**
         * Prepend, append, or play the supplied tracks next. Duplicates are preserved.
         *
         * @thread_any
         */
        mc_result InsertResult(const TrackList& result, mc_playback_track_action action) {
            return mc_playback_insert_result(this->handle.get(), result.Get(), action);
        }

        /**
         * Move a row between zero-based positions in the captured queue.
         *
         * @thread_any
         */
        mc_result Move(const PlayQueue& queue, size_t from, size_t to) {
            return mc_playback_queue_move(this->handle.get(), queue.queue.get(), from, to);
        }

        /**
         * Play one track now or add it to the queue using the requested action.
         *
         * @thread_any
         */
        mc_result UseTrack(const TrackRef& track, mc_playback_track_action action) {
            return mc_playback_use_track(this->handle.get(), track.Get(), action);
        }

        /**
         * Remove the row at the zero-based index in the captured queue.
         *
         * @thread_any
         */
        mc_result Remove(const PlayQueue& queue, size_t index) {
            return mc_playback_queue_remove(this->handle.get(), queue.queue.get(), index);
        }

        /**
         * Remove all entries from the selected queue.
         *
         * @thread_any
         */
        mc_result ClearQueue() { return mc_playback_queue_clear(this->handle.get()); }

    private:
        static bool Unavailable(mc_result result) noexcept {
            return result == MC_ERROR_NOT_FOUND || result == MC_ERROR_BUSY ||
                result == MC_ERROR_IO || result == MC_ERROR_UNSUPPORTED;
        }

        /* Releases the C handle and its subscription, leaving playback active.
           Stateless; copying or moving it does not affect handle ownership. */
        struct Deleter {
            void operator()(mc_playback* handle) const noexcept { mc_playback_destroy(&handle); }
        };
        std::unique_ptr<mc_playback, Deleter> handle;
    };

    inline Playback Context::GetPlayback() const {
        mc_playback* playback = nullptr;
        const auto status = mc_context_get_playback(this->context, &playback);
        if (status != MC_OK) {
            throw Error(status);
        }
        return Playback(playback);
    }

    /**
     * Own a playback handle and its event subscription. Destruction drops pending callbacks. Use a
     * separate handle for each subscriber. This object cannot be copied or moved.
     */
    class PlaybackEventSubscription {
    public:
        /** Receive the kind of playback change on the dispatcher. */
        using Callback = std::function<void(mc_playback_event event)>;

        /**
         * Take ownership of the handle and subscribe to the selected events. An empty filter selects
         * all events. Throws Error if registration fails.
         *
         * @thread_any
         */
        PlaybackEventSubscription(Playback playback, Callback callback, const std::vector<mc_playback_event>& events = {})
            : callback(std::make_shared<Callback>(std::move(callback))), playback(std::move(playback))
        {
            if (!*this->callback) {
                throw Error(MC_ERROR_INVALID_ARGUMENT);
            }
            const auto status = this->playback.SetChangedCallback(Notify, this, events);
            if (status != MC_OK) {
                throw Error(status);
            }
        }
        PlaybackEventSubscription(const PlaybackEventSubscription& other) = delete;
        PlaybackEventSubscription(PlaybackEventSubscription&& other) = delete;

        PlaybackEventSubscription& operator=(const PlaybackEventSubscription& other) = delete;
        PlaybackEventSubscription& operator=(PlaybackEventSubscription&& other) = delete;

    private:
        static void MC_CALL Notify(void* data, mc_playback_event event) {
            /* The callback may destroy its own subscription. */
            const auto callback = static_cast<PlaybackEventSubscription*>(data)->callback;
            (*callback)(event);
        }

        std::shared_ptr<const Callback> callback;
        Playback playback;
    };

    /**
     * Read the preamp and ReplayGain settings used for subsequent tracks.
     *
     * @thread_any
     */
    inline mc_playback_gain_settings ReadPlaybackGainSettings() {
        mc_playback_gain_settings settings {};
        const auto result = mc_playback_get_gain_settings(&settings);
        if (result != MC_OK && result != MC_ERROR_UNSUPPORTED) {
            throw Error(result);
        }
        return settings;
    }

    /**
     * Save a preamp adjustment between -20 and 20 dB.
     *
     * @thread_any
     */
    inline mc_result SetPreamp(double decibels) {
        return mc_playback_set_preamp(decibels);
    }

    /**
     * Save the ReplayGain mode for subsequent tracks.
     *
     * @thread_any
     */
    inline mc_result SetReplayGain(mc_replay_gain_mode mode) {
        return mc_playback_set_replay_gain(mode);
    }

/** @} */

} } }

#endif
