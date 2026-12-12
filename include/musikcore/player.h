#ifndef MUSIKCORE_PLAYER_H
#define MUSIKCORE_PLAYER_H

/**
 * @file
 * @brief Play a file or URI and follow its playback state.
 */

#include <musikcore/context.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_player
 * @{
 */

/**
 * Play a URI without opening a library or running the indexer.
 *
 * Create the context with MC_SERVICE_PLUGINS enabled. Call player functions directly from any ordinary thread.
 * A worker may wait for the context dispatcher to run the call.
 */
typedef struct mc_player mc_player;

/** Current state of a URI player. */
typedef enum mc_player_state MC_ENUM_BASE {
    MC_PLAYER_STOPPED, /**< The player is stopped. */
    MC_PLAYER_BUFFERING, /**< The player is opening or buffering the URI. */
    MC_PLAYER_PLAYING, /**< Audio is playing. */
    MC_PLAYER_PAUSED, /**< Playback is paused. */
    MC_PLAYER_FINISHED, /**< Playback reached the end of the URI. */
    MC_PLAYER_FAILED /**< Playback failed. */
} mc_player_state;
MC_CHECK_ENUM(mc_player_state);

/** Playback state at the time of the read or callback. */
typedef struct mc_player_snapshot {
    /** Size in bytes. Initialize the struct with MC_PLAYER_SNAPSHOT_DEFAULT. */
    uint32_t struct_size;

    /** Current playback state. Defaults to MC_PLAYER_STOPPED. */
    mc_player_state state;

    /** Current position in seconds, or the requested position during a seek. Defaults to zero. */
    double position;

    /** Duration in seconds. A value of zero or less means unknown. Defaults to -1. */
    double duration;

    /** Volume from 0 to 1. Defaults to 1. */
    double volume;
} mc_player_snapshot;

/** Initial values for a playback snapshot. */
#define MC_PLAYER_SNAPSHOT_DEFAULT { sizeof(mc_player_snapshot), MC_PLAYER_STOPPED, 0, -1, 1 }

/**
 * Receive the latest state during `mc_context_dispatch()`. Several changes
 * can lead to a single callback. Keep user_data valid until replacing or removing the callback,
 * or until context shutdown returns.
 *
 * @lifetime_callback{Snapshot}
 */
typedef void (MC_CALL *mc_player_changed_fn)(void* user_data, const mc_player_snapshot* snapshot);

/**
 * Create a player with its own output. Players share plugin and output settings.
 * Whether their audio can mix depends on the output.
 *
 * @param context Context that supplies playback services.
 * @param[out] out_player Address of a pointer initialized to NULL. On success,
 *             release the player with `mc_player_destroy()`.
 *
 * @owner_caller{Returned player}
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_create(mc_context* context, mc_player** out_player);

/**
 * Start opening a file or URI for playback.
 *
 * @param player Player to use for playback.
 * @param uri Nonempty UTF-8 path or URI. The player copies it before returning.
 *            URIs with the `file://` scheme accept an empty host or localhost and a percent-encoded
 *            path. Support for other schemes depends on the installed plugins.
 * @retval MC_OK The player accepted the request. If opening the file or URI
 *         later fails, the player reports MC_PLAYER_FAILED.
 * @retval MC_ERROR_UNSUPPORTED The URI uses the reserved musikcore scheme.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_play_uri(mc_player* player, mc_string_view uri);

/**
 * Pause playback. Output device errors are returned to the caller.
 *
 * @retval MC_ERROR_IN_FLIGHT The output is still writing or draining audio.
 *         Try again or stop playback.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_pause(mc_player* player);

/**
 * Resume paused playback. Output device errors are returned to the caller.
 *
 * @retval MC_ERROR_IN_FLIGHT The output is still writing or draining audio.
 *         Try again or stop playback.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_resume(mc_player* player);

/**
 * Stop playing the current URI.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_stop(mc_player* player);

/**
 * Seek to a position in seconds. Seeking resumes paused playback.
 * The source and decoder must support seeking.
 *
 * @param player Player to seek.
 * @param seconds Finite position at or after the start of the track.
 * @retval MC_ERROR_BUSY The player is buffering.
 * @retval MC_ERROR_NOT_FOUND There is no active track or the seek failed.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_seek(mc_player* player, double seconds);

/**
 * Set the volume for this player. Pass a finite value from 0 to 1.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_set_volume(mc_player* player, double volume);

/**
 * Read the current playback state.
 *
 * @param player Player to read.
 * @param[out] snapshot Initialize with MC_PLAYER_SNAPSHOT_DEFAULT before calling.
 *             On failure the caller keeps the previous contents.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_get_snapshot(const mc_player* player, mc_player_snapshot* snapshot);

/**
 * Receive state changes during context dispatch. Pass NULL to remove the
 * callback. Replacing the callback discards notifications queued for the old one.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_set_callback(mc_player* player, mc_player_changed_fn callback, void* user_data);

/**
 * Stop the player and wait for playback to finish shutting down. After context shutdown,
 * player operations return MC_ERROR_NOT_FOUND. You can still destroy the player from any ordinary thread.
 *
 * @param[in,out] player Address of the handle to release. On success the function
 *                sets it to NULL. Passing NULL or an already empty handle is safe.
 * @retval MC_ERROR_BUSY Called from this player's callback. The handle is still
 *         valid. Destroy it after the callback returns.
 *
 * @thread_any
 */
MC_API mc_result MC_CALL mc_player_destroy(mc_player** player);

/** @} */

#ifdef __cplusplus
}
#endif
#endif
