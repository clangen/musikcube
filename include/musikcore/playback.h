#ifndef MUSIKCORE_PLAYBACK_H
#define MUSIKCORE_PLAYBACK_H

/** @file
 * @brief Control library playback, inspect the current track, and edit the play queue.
 *
 * Live playback handles follow the selected destination. Queue snapshots keep their captured
 * order until released. Initialize output handle slots to NULL before requesting a new handle.
 * Keep handles alive throughout calls, including calls from other threads.
 *
 * Live operations run on the context dispatcher. Call them directly from any ordinary thread.
 * A worker may block until the host dispatches. Keep the dispatcher running and release
 * locks it needs before calling. A queued call can return MC_ERROR_STALE_SNAPSHOT if
 * the destination changes. Reading a captured queue snapshot does not require dispatch.
 *
 * When controlling a remote server, a successful queue edit means the command was accepted
 * for sending. Observe the queue for the result. The server can reject an edit if the queue
 * changes in transit. Remote commands accept at most 100,000 track IDs.
 */

#include <musikcore/abi.h>
#include <musikcore/library.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_playback
 * @{
 */

/** Choose which ReplayGain tags to apply when loading tracks. */
typedef enum mc_replay_gain_mode MC_ENUM_BASE {
    MC_REPLAY_GAIN_DISABLED, /**< Disable normalization. */
    MC_REPLAY_GAIN_TRACK, /**< Use the gain tagged for the individual track. */
    MC_REPLAY_GAIN_ALBUM /**< Use the album gain to preserve relative levels between tracks. */
} mc_replay_gain_mode;
MC_CHECK_ENUM(mc_replay_gain_mode);

/** Preamp and ReplayGain settings used for subsequent track loads. */
typedef struct mc_playback_gain_settings {
    /** Gain adjustment in decibels. Defaults to 0 dB. */
    double preamp_db;
    /** Replay gain normalization mode. Defaults to disabled. */
    mc_replay_gain_mode replay_gain;
} mc_playback_gain_settings;

/**
 * Read the configured gain settings. Changes apply to subsequent track loads.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_get_gain_settings(mc_playback_gain_settings* settings);

/**
 * Persist a finite preamp adjustment between -20 and 20 dB.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_set_preamp(double decibels);

/**
 * Persist a replay gain normalization mode.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_set_replay_gain(mc_replay_gain_mode mode);

/** Transport command accepted by `mc_playback_control()`. */
typedef enum mc_playback_command MC_ENUM_BASE {
    MC_PLAYBACK_TOGGLE_PAUSE = 1, /**< Toggle between playing and paused. */
    MC_PLAYBACK_STOP, /**< Stop playback. */
    MC_PLAYBACK_NEXT, /**< Advance to the next track. */
    MC_PLAYBACK_PREVIOUS, /**< Go to the previous track. */
    MC_PLAYBACK_SEEK_BACK, /**< Seek backward by a fixed interval. */
    MC_PLAYBACK_SEEK_FORWARD, /**< Seek forward by a fixed interval. */
    MC_PLAYBACK_SEEK_BACK_PROPORTIONAL, /**< Seek backward by a fraction of the track duration. */
    MC_PLAYBACK_SEEK_FORWARD_PROPORTIONAL, /**< Seek forward by a fraction of the track duration. */
    MC_PLAYBACK_VOLUME_UP, /**< Increase the volume by one step. */
    MC_PLAYBACK_VOLUME_DOWN, /**< Decrease the volume by one step. */
    MC_PLAYBACK_TOGGLE_MUTE, /**< Toggle mute. */
    MC_PLAYBACK_TOGGLE_REPEAT, /**< Cycle through repeat modes. */
    MC_PLAYBACK_TOGGLE_SHUFFLE, /**< Toggle queue shuffle. */
    MC_PLAYBACK_PAUSE, /**< Pause playback. */
    MC_PLAYBACK_RESUME /**< Resume playback. */
} mc_playback_command;
MC_CHECK_ENUM(mc_playback_command);

/** Playback state of the selected destination. */
typedef enum mc_playback_transport_state MC_ENUM_BASE {
    MC_PLAYBACK_STOPPED = 1, /**< Playback has stopped. */
    MC_PLAYBACK_PAUSED, /**< Playback is paused. */
    MC_PLAYBACK_PREPARED, /**< The track is prepared for playback. */
    MC_PLAYBACK_PLAYING /**< Playback is running. */
} mc_playback_transport_state;
MC_CHECK_ENUM(mc_playback_transport_state);

/** Progress of the audio stream for the current track. */
typedef enum mc_playback_stream_state MC_ENUM_BASE {
    MC_PLAYBACK_STREAM_STOPPED = 0, /**< No audio stream is playing. */
    MC_PLAYBACK_STREAM_BUFFERING, /**< The stream is buffering audio. */
    MC_PLAYBACK_STREAM_BUFFERED, /**< The stream has buffered audio. */
    MC_PLAYBACK_STREAM_PLAYING, /**< The stream is playing. */
    MC_PLAYBACK_STREAM_ALMOST_DONE, /**< The stream is approaching its end. */
    MC_PLAYBACK_STREAM_FINISHED, /**< The stream finished playing. */
    MC_PLAYBACK_STREAM_DESTROYED, /**< The stream was released. */
    MC_PLAYBACK_STREAM_OPEN_FAILED /**< The stream could not be opened. */
} mc_playback_stream_state;
MC_CHECK_ENUM(mc_playback_stream_state);

/** Choose whether to repeat a track or the entire queue. */
typedef enum mc_playback_repeat_mode MC_ENUM_BASE {
    MC_PLAYBACK_REPEAT_OFF = 0, /**< Play through the queue once. */
    MC_PLAYBACK_REPEAT_TRACK, /**< Repeat the current track. */
    MC_PLAYBACK_REPEAT_LIST /**< Repeat the queue. */
} mc_playback_repeat_mode;
MC_CHECK_ENUM(mc_playback_repeat_mode);

/** Playback state and timing sampled together. Initialize with MC_PLAYBACK_STATE_DEFAULT. */
typedef struct mc_playback_state {
    /** Current transport state. */
    mc_playback_transport_state transport_state;
    /** Current playback position or pending seek position in seconds. */
    double position;
    /** Track duration in seconds. A nonpositive value means the duration is unknown. */
    double duration;
    /** Current volume from zero to one. */
    double volume;
    /** True when output is muted. */
    bool muted;
    /** Current stream state. */
    mc_playback_stream_state stream;
    /** Current repeat mode. */
    mc_playback_repeat_mode repeat;
    /** True when the queue is shuffled. */
    bool shuffled;
    /** True when the current track carries non-default replay gain or peak data. */
    bool has_replay_gain;
} mc_playback_state;

/** Initial values for playback state. */
#define MC_PLAYBACK_STATE_DEFAULT { MC_PLAYBACK_STOPPED, 0, 0, 0, false, \
    MC_PLAYBACK_STREAM_STOPPED, MC_PLAYBACK_REPEAT_OFF, false, false }

/**
 * Read the current playback state. Initialize state with MC_PLAYBACK_STATE_DEFAULT.
 * On failure, state keeps its previous contents.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_get_state(const mc_playback *playback, mc_playback_state *state);

/**
 * Return an owned reference to the active or buffering track in an empty output slot. Returns
 * MC_ERROR_NOT_FOUND if the track or its library is unavailable.
 *
 * @owner_caller{Returned track (release with `mc_track_ref_destroy()`)}
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_get_current_track(const mc_playback* playback, mc_track_ref** out_track);

/**
 * Copy the active or buffering track's loaded display metadata and library identifiers into an
 * owned single-track page. Pass an empty output slot. No library I/O is performed. Returns
 * MC_ERROR_NOT_FOUND when there is no active track or its library is unavailable. Release the page
 * with `mc_track_page_destroy()`.
 *
 * @owner_caller{Returned page}
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_get_current_track_metadata(const mc_playback* playback,
    mc_track_page** out_page);

/** Identifies the part of playback that changed. */
typedef enum mc_playback_event_type MC_ENUM_BASE {
    /** The active track changed or became unavailable. Stream progress has its own event. */
    MC_PLAYBACK_CHANGED_TRACK = 1,
    MC_PLAYBACK_CHANGED_STATE, /**< Playback started, paused, resumed, or stopped. */
    MC_PLAYBACK_CHANGED_STREAM, /**< The audio stream changed state. */
    MC_PLAYBACK_CHANGED_POSITION, /**< The playback position changed. */
    MC_PLAYBACK_CHANGED_VOLUME, /**< The volume or mute setting changed. */
    MC_PLAYBACK_CHANGED_MODE, /**< The shuffle or repeat mode changed. */
    /** Destination or availability changed. Reread with `mc_playback_get_status()`. */
    MC_PLAYBACK_CHANGED_TARGET
} mc_playback_event_type;
MC_CHECK_ENUM(mc_playback_event_type);

/** Data for mc_playback_event. Check the event type before reading a field. */
typedef union mc_playback_event_payload {
    uint64_t reserved; /**< No additional data for the current event types. */
} mc_playback_event_payload;

/**
 * The selected playback service changed. Read the value indicated by type.
 * Ignore unknown event types. Copy any data you need after the callback returns.
 * @lifetime_callback{Event and its payload}
 */
typedef struct mc_playback_event {
    uint32_t struct_size; /**< Size of this event in bytes. */
    mc_playback_event_type type; /**< Which change occurred. */
    mc_playback_event_payload payload; /**< Data for this event type. */
} mc_playback_event;

/** Initial values for mc_playback_event. */
#define MC_PLAYBACK_EVENT_DEFAULT \
    { sizeof(mc_playback_event), MC_PLAYBACK_CHANGED_TRACK, { 0 } }

/** Receive an event on the context dispatcher. */
typedef void (MC_CALL *mc_playback_changed_fn)(void* user_data, const mc_playback_event* event);

/**
 * Watch the selected playback service. Pass NULL and zero for all events, or list the events you want.
 * The context dispatcher calls each listener independently. Pass the address of a null handle.
 * @owner_caller{Subscription, release with mc_unregister_listener()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_register_listener(
    mc_playback* playback, mc_playback_changed_fn callback, void* data,
    const mc_playback_event_type* events, size_t event_count, mc_subscription** out_subscription);

/** Whether the selected destination is ready to accept playback commands. */
typedef enum mc_playback_availability MC_ENUM_BASE {
    MC_PLAYBACK_UNAVAILABLE, /**< The destination cannot accept commands. */
    MC_PLAYBACK_CONNECTING, /**< The remote connection is being established. */
    MC_PLAYBACK_READY /**< The destination is available for commands. */
} mc_playback_availability;
MC_CHECK_ENUM(mc_playback_availability);

/** Reports whether the selected playback service can accept commands. */
typedef struct mc_playback_status {
    /** Selected destination, local by default. */
    mc_playback_destination destination;
    /** Ready when the playback service can accept commands. Defaults to unavailable. */
    mc_playback_availability availability;
    /** MC_OK when ready, otherwise the reason that controls are unavailable. */
    mc_result result;
} mc_playback_status;

/** Initial values for a destination status. */
#define MC_PLAYBACK_STATUS_DEFAULT {MC_PLAYBACK_DESTINATION_LOCAL, MC_PLAYBACK_UNAVAILABLE, MC_ERROR_NOT_FOUND}

/**
 * Read destination availability without waiting for a reply from the server.
 * Initialize status with MC_PLAYBACK_STATUS_DEFAULT.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_get_status(const mc_playback* playback, mc_playback_status* status);

/**
 * Send a command to the selected playback service. Local commands apply immediately.
 * Remote success means accepted for sending. Observe playback changes for the resulting state. A
 * disconnected command is never retried automatically. Returns MC_ERROR_NOT_FOUND after the session ends.
 *
 * A local pause, resume, or pause toggle can return MC_ERROR_IN_FLIGHT while the output is busy.
 * The command did not change playback. If the same track and destination are still active, you can
 * retry with MC_PLAYBACK_PAUSE or MC_PLAYBACK_RESUME to request the intended state explicitly.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_control(mc_playback* playback, mc_playback_command command);

/**
 * Seek to a finite, nonnegative position in seconds. Remote success means accepted for sending.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_seek(mc_playback* playback, double seconds);

/**
 * Set the volume to a finite fraction from zero to one. Remote success means accepted for sending.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_set_volume(mc_playback* playback, double volume);

/**
 * Replace the queue with the ordered tracks and start playback at the zero-based index.
 *
 * @retval MC_ERROR_NOT_FOUND The index is out of range or the tracks are for display only.
 * @retval MC_ERROR_STALE_SNAPSHOT The tracks belong to a different remote session or database.
 * @retval MC_ERROR_REQUEST_TOO_LARGE The remote command would send more than 100,000 track IDs.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_play_result(mc_playback *playback, const mc_track_list *result, size_t index);

/** Choose one queue action per call. */
typedef enum mc_playback_track_action MC_ENUM_BASE {
    MC_PLAYBACK_TRACK_PLAY_NOW = 1, /**< Replace the queue and start this track. */
    MC_PLAYBACK_TRACK_PLAY_NEXT, /**< Insert after the current queue entry, or append if there is none. */
    MC_PLAYBACK_TRACK_APPEND, /**< Add to the end of the queue. */
    MC_PLAYBACK_TRACK_PREPEND /**< Add to the start of the queue. */
} mc_playback_track_action;
MC_CHECK_ENUM(mc_playback_track_action);

/**
 * Play a track immediately or add it to the queue.
 *
 * @param playback Playback session to update.
 * @param track Track to play or queue.
 * @param action Pass one of @ref MC_PLAYBACK_TRACK_PLAY_NOW, @ref MC_PLAYBACK_TRACK_PLAY_NEXT,
 *               @ref MC_PLAYBACK_TRACK_APPEND, or @ref MC_PLAYBACK_TRACK_PREPEND.
 *
 * @code{.c}
 * mc_result result = mc_playback_use_track(playback, track, MC_PLAYBACK_TRACK_PLAY_NEXT);
 * @endcode
 *
 * Local playback accepts tracks from multiple libraries. Remote playback requires the destination's library.
 * @retval MC_ERROR_NOT_FOUND The track's local library is unavailable.
 * @retval MC_ERROR_STALE_SNAPSHOT The track belongs to a different remote library.
 * @retval MC_ERROR_UNSUPPORTED The action is unknown.
 *
 * @lifetime_call{Track}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_use_track(
    mc_playback *playback, const mc_track_ref *track, mc_playback_track_action action);

/** An owned, read-only snapshot of the play queue. Keep it alive while reading its rows or IDs. */
typedef struct mc_play_queue mc_play_queue;

/**
 * Capture the ordered queue.
 *
 * @owner_caller{Returned snapshot (release with `mc_play_queue_destroy()`)}
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_get_queue(const mc_playback *playback, mc_play_queue **out_queue);

/**
 * Release the queue snapshot and clear the pointer. Finish all reads before releasing it. NULL is
 * accepted.
 *
 * @thread_any
 */
MC_API void MC_CALL mc_play_queue_destroy(mc_play_queue **queue);

/**
 * Number of queue entries, including entries whose library IDs are unavailable. NULL returns zero.
 *
 * @thread_any
 */
MC_API size_t MC_CALL mc_play_queue_get_count(const mc_play_queue* queue);

/**
 * Read the track IDs in queue order, preserving duplicates. Returns NULL and writes zero to
 * out_count if rows span libraries, have unavailable libraries or are display-only. Use
 * `mc_play_queue_get_count()` for the size and `mc_play_queue_get_tracks()` for individual rows.
 *
 * @owner_object{ID array (queue snapshot)}
 * @lifetime_owner{ID array}
 *
 * @thread_any
 */
MC_API const int64_t *MC_CALL mc_play_queue_get_ids(const mc_play_queue *queue, size_t *out_count);

/**
 * Identifies the captured order within one playback session. A server may send this token to
 * clients to reject delayed edits. NULL returns zero.
 *
 * @thread_any
 */
MC_API uint64_t MC_CALL mc_play_queue_get_revision(const mc_play_queue* queue);

/**
 * Compare queue revisions. Position changes alone leave rows unchanged.
 *
 * @thread_any
 */
MC_API bool MC_CALL mc_play_queue_same_entries(const mc_play_queue* queue, const mc_play_queue* previous);

/**
 * Return an owned selection sharing the ordered rows. Each row may have a different library.
 * If the server's library is inaccessible,
 * `mc_track_list_read_async()` can still read display metadata by queue position. Library
 * operations on those rows return MC_ERROR_NOT_FOUND.
 *
 * @owner_caller{Returned list (release with `mc_track_list_destroy()`)}
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_play_queue_get_tracks(const mc_play_queue* queue, mc_track_list** result);

/**
 * Returns SIZE_MAX when the queue has no current entry.
 *
 * @thread_any
 */
MC_API size_t MC_CALL mc_play_queue_get_current_index(const mc_play_queue *queue);

/**
 * Return the retained row index, including after playback stops, or SIZE_MAX if none exists.
 *
 * @thread_any
 */
MC_API size_t MC_CALL mc_play_queue_get_retained_index(const mc_play_queue *queue);

/**
 * Replace the queue without starting playback. Local playback accepts a selection from any
 * combination of libraries. A playing or starting track keeps its original library. If the
 * selection omits that track, it continues outside the queue and Next starts at the first
 * playable entry. Remote playback accepts only tracks from the destination's library.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_replace_queue(mc_playback *playback, const mc_track_list *result);

/**
 * Replace the queue while retaining active playback. Index must identify an entry in the ordered
 * result. An index outside that result returns MC_ERROR_NOT_FOUND before sending a remote command.
 * When the entry at index matches the active track's library and ID, it becomes the current
 * entry. Otherwise the same matching rules apply as for mc_playback_replace_queue().
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_hot_swap_queue(mc_playback* playback, const mc_track_list* result, size_t index);

/**
 * Insert the tracks in result order, keeping duplicates. Pass @ref MC_PLAYBACK_TRACK_PLAY_NEXT,
 * @ref MC_PLAYBACK_TRACK_APPEND, or @ref MC_PLAYBACK_TRACK_PREPEND as the action.
 * An empty result has no effect. Local playback accepts tracks from different libraries.
 * Remote playback rejects mixed input with MC_ERROR_LIBRARY_MISMATCH before sending any IDs.
 * To replace the queue and start playback, call mc_playback_play_result().
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_insert_result(mc_playback* playback, const mc_track_list* result,
    mc_playback_track_action action);

/**
 * Return whether shuffle was enabled when the queue was captured. NULL returns false.
 *
 * @thread_any
 */
MC_API bool MC_CALL mc_play_queue_is_shuffled(const mc_play_queue *queue);

/**
 * Request playback of an entry in the supplied snapshot. A stale snapshot
 * returns MC_ERROR_STALE_SNAPSHOT. An unavailable entry returns MC_ERROR_NOT_FOUND.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_play_queue_entry(
    mc_playback *playback, const mc_play_queue *queue, size_t index);

/** Identifies the notification sent to the listener. */
typedef enum mc_play_queue_event_type MC_ENUM_BASE {
    MC_PLAY_QUEUE_CHANGED /**< The play queue changed. Read the current queue. */
} mc_play_queue_event_type;
MC_CHECK_ENUM(mc_play_queue_event_type);

/** Data for mc_play_queue_event. Check the event type before reading a field. */
typedef union mc_play_queue_event_payload {
    uint64_t reserved; /**< No additional data for the current event types. */
} mc_play_queue_event_payload;

/**
 * The play queue changed. Read the current queue.
 * Ignore unknown event types. Copy any data you need after the callback returns.
 * @lifetime_callback{Event and its payload}
 */
typedef struct mc_play_queue_event {
    uint32_t struct_size; /**< Size of this event in bytes. */
    mc_play_queue_event_type type; /**< Which change occurred. */
    mc_play_queue_event_payload payload; /**< Data for this event type. */
} mc_play_queue_event;

/** Initial values for mc_play_queue_event. */
#define MC_PLAY_QUEUE_EVENT_DEFAULT \
    { sizeof(mc_play_queue_event), MC_PLAY_QUEUE_CHANGED, { 0 } }

/** Receive an event on the context dispatcher. */
typedef void (MC_CALL *mc_play_queue_changed_fn)(void* user_data, const mc_play_queue_event* event);

/**
 * Watch for changes to the play queue. Read the queue again when the callback runs.
 * During local playback, a saved row can become available when its library connects
 * in the background. Read metadata from the new snapshot even if the row count is unchanged.
 * The context dispatcher calls each listener independently. Pass the address of a null handle.
 * @owner_caller{Subscription, release with mc_unregister_listener()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_play_queue_register_listener(
    mc_playback* playback, mc_play_queue_changed_fn callback, void* data, mc_subscription** out_subscription);

/**
 * Move the row at `from` to position `to` (both zero-based) in the captured queue. A stale snapshot
 * returns MC_ERROR_STALE_SNAPSHOT. An unavailable entry returns MC_ERROR_NOT_FOUND.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_queue_move(
    mc_playback *playback, const mc_play_queue *queue, size_t from, size_t to);

/**
 * Remove the entry at the zero-based index in this snapshot. A stale snapshot returns
 * MC_ERROR_STALE_SNAPSHOT.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_queue_remove(
    mc_playback *playback, const mc_play_queue *queue, size_t index);

/**
 * Remove all entries from the selected queue.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_playback_queue_clear(mc_playback *playback);

/**
 * Release the handle and clear the pointer. NULL is accepted. Playback and its queue remain active.
 *
 * @thread_any
 */
MC_API void MC_CALL mc_playback_destroy(mc_playback **playback);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
