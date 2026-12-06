#ifndef MUSIKCORE_PLAYBACK_H
#define MUSIKCORE_PLAYBACK_H

#include <musikcore/abi.h>
#include <musikcore/library.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call playback operations from any ordinary thread. Live operations run on the
   context dispatcher. On another thread the call may block until the host dispatches.
   Keep the dispatcher running and avoid holding locks it needs. Live calls are unsafe
   in wakeup hooks and real-time audio callbacks. If the destination
   changes while a call is queued, the call returns MC_ERROR_STALE_SNAPSHOT.
   Read captured queue snapshots directly on any thread. Finish calls using a
   handle before destroying it. Required handles and output
   slots are non-null. New queue output slots must be initialized to null and
   remain unchanged on failure. Destroy functions accept null slots and clear
   owned handles. Snapshot accessors accept null and return empty sentinels.
   Releasing a snapshot or handle never stops the playback session. */

typedef uint32_t mc_replay_gain_mode;
enum {
    MC_REPLAY_GAIN_DISABLED,
    MC_REPLAY_GAIN_TRACK,
    MC_REPLAY_GAIN_ALBUM
};

typedef struct mc_playback_gain_settings {
    /* Gain adjustment in decibels. Defaults to 0 dB. */
    double preamp_db;
    /* Replay gain normalization mode. Defaults to disabled. */
    mc_replay_gain_mode replay_gain;
} mc_playback_gain_settings;

/* Read configured gain settings. Changes apply to subsequent track loads. */
MC_API mc_result MC_CALL mc_playback_get_gain_settings(mc_playback_gain_settings* settings);
/* Persist a finite preamp adjustment between -20 and 20 dB. */
MC_API mc_result MC_CALL mc_playback_set_preamp(double decibels);
/* Persist a replay gain normalization mode. */
MC_API mc_result MC_CALL mc_playback_set_replay_gain(mc_replay_gain_mode mode);

typedef uint32_t mc_playback_command;
enum {
    MC_PLAYBACK_TOGGLE_PAUSE = 1,
    MC_PLAYBACK_STOP,
    MC_PLAYBACK_NEXT,
    MC_PLAYBACK_PREVIOUS,
    MC_PLAYBACK_SEEK_BACK,
    MC_PLAYBACK_SEEK_FORWARD,
    MC_PLAYBACK_SEEK_BACK_PROPORTIONAL,
    MC_PLAYBACK_SEEK_FORWARD_PROPORTIONAL,
    MC_PLAYBACK_VOLUME_UP,
    MC_PLAYBACK_VOLUME_DOWN,
    MC_PLAYBACK_TOGGLE_MUTE,
    MC_PLAYBACK_TOGGLE_REPEAT,
    MC_PLAYBACK_TOGGLE_SHUFFLE,
    MC_PLAYBACK_SET_POSITION,
    MC_PLAYBACK_SET_VOLUME,
    MC_PLAYBACK_PAUSE,
    MC_PLAYBACK_RESUME
};

typedef uint32_t mc_playback_state;
enum {
    MC_PLAYBACK_STOPPED = 1,
    MC_PLAYBACK_PAUSED,
    MC_PLAYBACK_PREPARED,
    MC_PLAYBACK_PLAYING
};

typedef uint32_t mc_playback_stream_state;
enum {
    MC_PLAYBACK_STREAM_STOPPED = 0,
    MC_PLAYBACK_STREAM_BUFFERING,
    MC_PLAYBACK_STREAM_BUFFERED,
    MC_PLAYBACK_STREAM_PLAYING,
    MC_PLAYBACK_STREAM_ALMOST_DONE,
    MC_PLAYBACK_STREAM_FINISHED,
    MC_PLAYBACK_STREAM_DESTROYED,
    MC_PLAYBACK_STREAM_OPEN_FAILED
};

typedef uint32_t mc_playback_repeat_mode;
enum {
    MC_PLAYBACK_REPEAT_OFF = 0,
    MC_PLAYBACK_REPEAT_TRACK,
    MC_PLAYBACK_REPEAT_LIST
};

typedef struct mc_playback_snapshot {
    /* Size of this structure in bytes. Initialize with MC_PLAYBACK_SNAPSHOT_DEFAULT. */
    uint32_t struct_size;
    /* Current transport state. */
    mc_playback_state state;
    /* Current playback position or pending seek position in seconds. */
    double position;
    /* Track duration in seconds. A nonpositive value means the duration is unknown. */
    double duration;
    /* Current volume from zero to one. */
    double volume;
    /* True when output is muted. */
    bool muted;
    /* Current stream state. */
    mc_playback_stream_state stream;
    /* Current repeat mode. */
    mc_playback_repeat_mode repeat;
    /* True when the queue is shuffled. */
    bool shuffled;
    /* True when the current track carries non-default replay gain or peak data. */
    bool has_replay_gain;
} mc_playback_snapshot;

#define MC_PLAYBACK_SNAPSHOT_DEFAULT { sizeof(mc_playback_snapshot), MC_PLAYBACK_STOPPED, 0, 0, 0, false, \
    MC_PLAYBACK_STREAM_STOPPED, MC_PLAYBACK_REPEAT_OFF, false, false }

/* Sample the session. On failure, snapshot remains unchanged. */
MC_API mc_result MC_CALL mc_playback_get_snapshot(const mc_playback *playback, mc_playback_snapshot *snapshot);

/* Return an owned reference to the active or buffering track in an empty output
   slot. Returns MC_ERROR_NOT_FOUND if the track or its origin is unavailable. */
MC_API mc_result MC_CALL mc_playback_get_current_track(const mc_playback* playback, mc_track_ref** out_track);

/* Copy the active or buffering track's loaded display
   metadata and library identifiers into an owned single-track page. Pass an empty output slot.
   No library I/O is performed. Returns MC_ERROR_NOT_FOUND when there is no
   active track or its origin is unavailable.
   Release the page with mc_track_page_destroy. */
MC_API mc_result MC_CALL mc_playback_get_current_track_metadata(const mc_playback* playback,
    mc_track_page** out_page);

typedef enum mc_playback_event {
    /* The active track changed or became unavailable. Stream progress has its own event. */
    MC_PLAYBACK_CHANGED_TRACK = 1,
    MC_PLAYBACK_CHANGED_STATE,
    MC_PLAYBACK_CHANGED_STREAM,
    MC_PLAYBACK_CHANGED_POSITION,
    MC_PLAYBACK_CHANGED_VOLUME,
    MC_PLAYBACK_CHANGED_MODE,
    /* destination or availability changed. reread with `mc_playback_get_status()`. */
    MC_PLAYBACK_CHANGED_TARGET
} mc_playback_event;

typedef void (MC_CALL *mc_playback_changed_fn)(void *user_data, mc_playback_event event);
/* Register, replace, or unsubscribe from any thread. Pass NULL to unsubscribe.
   Each handle has its own subscription, independent of queue notifications.
   An empty event list subscribes to all kinds. A nonempty list is copied
   during registration. Repeated pending events of one kind may be coalesced.
   application handles initially deliver MC_PLAYBACK_CHANGED_TARGET when subscribed to it.
   Each callback receives one event kind indicating which state to reread. Callbacks run
   outside engine locks on the owner thread and may call playback APIs.
   Replacement, unsubscription, and handle destruction discard queued delivery
   and wait for a callback running on another thread. A callback can unsubscribe
   itself. Keep user_data alive through any invocation that has already started. */
MC_API mc_result MC_CALL mc_playback_set_changed_callback(
    mc_playback *playback, mc_playback_changed_fn callback, void *user_data,
    const mc_playback_event *events, size_t event_count);

typedef uint32_t mc_playback_availability;
enum {
    MC_PLAYBACK_UNAVAILABLE,
    MC_PLAYBACK_CONNECTING,
    MC_PLAYBACK_READY
};

/* describes the selected player's reachability when rendering transport controls. */
typedef struct mc_playback_status {
    /* caller's structure size in bytes. */
    uint32_t struct_size;
    /* selected destination, local by default. */
    mc_playback_destination destination;
    /* ready when the player can accept commands. defaults to unavailable. */
    mc_playback_availability availability;
    /* MC_OK when ready, otherwise the reason that controls are unavailable. */
    mc_result result;
} mc_playback_status;

#define MC_PLAYBACK_STATUS_DEFAULT {sizeof(mc_playback_status), MC_PLAYBACK_DESTINATION_LOCAL, MC_PLAYBACK_UNAVAILABLE, MC_ERROR_NOT_FOUND}

/* sample the destination without waiting for remote I/O. */
MC_API mc_result MC_CALL mc_playback_get_status(const mc_playback* playback, mc_playback_status* status);

/* submit a command to the selected player. local commands apply
   immediately. remote success means accepted for sending. observe playback changes
   for the resulting state. a disconnected command is never retried automatically.
   Value is seconds for SET_POSITION, or a fraction from zero to one for SET_VOLUME.
   Other commands ignore value.
   returns MC_ERROR_NOT_FOUND after the session ends. */
MC_API mc_result MC_CALL mc_playback_control(mc_playback *playback, mc_playback_command command, double value);

/* replace the queue with the ordered result and request playback from index.
   all track and queue mutations below return MC_OK on remote send admission. observe a fresh
   snapshot for the resulting state. a server can reject an edit made stale in transit.
   a missing entry or display-only track returns MC_ERROR_NOT_FOUND. on a remote destination,
   a library or connection generation mismatch returns MC_ERROR_STALE_SNAPSHOT. remote commands
   carrying more than 100,000 track IDs return MC_ERROR_REQUEST_TOO_LARGE. */
MC_API mc_result MC_CALL mc_playback_play_result(mc_playback *playback, const mc_track_list *result, size_t index);

typedef uint32_t mc_playback_track_action;
enum {
    MC_PLAYBACK_TRACK_PLAY_NOW = 1,
    MC_PLAYBACK_TRACK_PLAY_NEXT,
    MC_PLAYBACK_TRACK_APPEND,
    MC_PLAYBACK_TRACK_PREPEND
};

/* Play now replaces the queue. Play next inserts after the retained position, or appends if absent.
   The caller must keep track valid until the call returns.
   an unavailable local origin returns MC_ERROR_NOT_FOUND. a mismatched remote origin
   returns MC_ERROR_STALE_SNAPSHOT. */
MC_API mc_result MC_CALL mc_playback_use_track(
    mc_playback *playback, const mc_track_ref *track, mc_playback_track_action action);

typedef struct mc_play_queue mc_play_queue;

/* Capture the ordered queue. The caller owns the returned snapshot. */
MC_API mc_result MC_CALL mc_playback_get_queue(const mc_playback *playback, mc_play_queue **out_queue);
MC_API void MC_CALL mc_play_queue_destroy(mc_play_queue **queue);
/* number of queue entries, including entries whose library IDs are unavailable. null returns zero. */
MC_API size_t MC_CALL mc_play_queue_get_count(const mc_play_queue* queue);
/* snapshot-owned track IDs, valid until snapshot destruction. duplicates are preserved.
   when the server's queue belongs to a third library, returns null and writes zero to out_count. use `mc_play_queue_get_count()` for its size. */
MC_API const int64_t *MC_CALL mc_play_queue_get_ids(const mc_play_queue *queue, size_t *out_count);
/* identifies the captured order within one playback session. a server may send
   this token to clients to reject delayed edits. null returns zero. */
MC_API uint64_t MC_CALL mc_play_queue_get_revision(const mc_play_queue* queue);
/* Compare queue revisions. Position changes alone leave rows unchanged. */
MC_API bool MC_CALL mc_play_queue_same_entries(const mc_play_queue* queue, const mc_play_queue* previous);
/* return an owned selection sharing the ordered rows. if the server's library is
   inaccessible, `mc_track_list_read_async()` can still read display metadata
   by queue position. library operations on those rows return MC_ERROR_NOT_FOUND. */
MC_API mc_result MC_CALL mc_play_queue_get_tracks(const mc_play_queue* queue, mc_track_list** result);
/* Returns SIZE_MAX when the queue has no current entry. */
MC_API size_t MC_CALL mc_play_queue_get_current_index(const mc_play_queue *queue);
/* Returns the retained playback position, including after Stop, or SIZE_MAX. */
MC_API size_t MC_CALL mc_play_queue_get_retained_index(const mc_play_queue *queue);
/* Load an ordered result from the selected library without starting playback. */
MC_API mc_result MC_CALL mc_playback_replace_queue(mc_playback *playback, const mc_track_list *result);

/* replace the queue while retaining active playback. index must identify an entry in the ordered result.
   an index outside that result returns MC_ERROR_NOT_FOUND before sending a remote command. */
MC_API mc_result MC_CALL mc_playback_hot_swap_queue(mc_playback* playback, const mc_track_list* result, size_t index);
/* Insert the ordered result using prepend, append, or play next. Duplicates are preserved. */
MC_API mc_result MC_CALL mc_playback_insert_result(mc_playback* playback, const mc_track_list* result,
    mc_playback_track_action action);
MC_API bool MC_CALL mc_play_queue_is_shuffled(const mc_play_queue *queue);
/* Request playback of an entry in the supplied snapshot.
   A stale snapshot returns MC_ERROR_STALE_SNAPSHOT. An unavailable entry returns MC_ERROR_NOT_FOUND. */
MC_API mc_result MC_CALL mc_playback_play_queue_entry(
    mc_playback *playback, const mc_play_queue *queue, size_t index);

typedef void (MC_CALL *mc_play_queue_changed_fn)(void *user_data);
/* The dispatcher delivers changes outside the engine's signal locks.
   Pending notifications may be coalesced. Replacing the callback discards pending delivery.
   Pass NULL to unsubscribe. Keep user_data alive until unsubscription or handle destruction. */
MC_API mc_result MC_CALL mc_playback_set_queue_changed_callback(
    mc_playback *playback, mc_play_queue_changed_fn callback, void *user_data);

/* Edit zero-based positions from the supplied snapshot.
   A stale snapshot returns MC_ERROR_STALE_SNAPSHOT. An unavailable entry returns MC_ERROR_NOT_FOUND. */
MC_API mc_result MC_CALL mc_playback_queue_move(
    mc_playback *playback, const mc_play_queue *queue, size_t from, size_t to);
MC_API mc_result MC_CALL mc_playback_queue_remove(
    mc_playback *playback, const mc_play_queue *queue, size_t index);
MC_API mc_result MC_CALL mc_playback_queue_clear(mc_playback *playback);
/* Release the handle. The playback session and its queue remain active. */
MC_API void MC_CALL mc_playback_destroy(mc_playback **playback);

#ifdef __cplusplus
}
#endif

#endif
