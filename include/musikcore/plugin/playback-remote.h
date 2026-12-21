#ifndef MUSIKCORE_PLUGIN_PLAYBACK_REMOTE_H
#define MUSIKCORE_PLUGIN_PLAYBACK_REMOTE_H

/**
 * @file
 * @brief Control playback and receive updates from a playback remote plugin.
 */

#include <musikcore/playback.h>
#include <musikcore/library.h>
#include <musikcore/equalizer.h>
#include <musikcore/output.h>
#include <musikcore/indexer.h>
#include <musikcore/plugin/services.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_remote
 * @{
 */

/** Capability ID for a playback remote plugin. */
#define MC_PLUGIN_CAPABILITY_PLAYBACK_REMOTE "org.musikcube.playback_remote"

/** Maximum number of commands one remote can have waiting to run. */
/** @ingroup c_remote */
enum {
    MC_PLAYBACK_REMOTE_MAX_PENDING_COMMANDS = 64 /**< Maximum number of queued playback remote commands. */
};

/**
 * Receive the final result of a command on the context dispatcher.
 * Do not wait here for another command to finish on that thread.
 */
typedef void (MC_CALL* mc_playback_remote_completion_fn)(void* user_data, mc_result result);

/**
 * Receive a playback handle on the context dispatcher. Cancellation passes NULL.
 * Do not block this thread.
 *
 * @owner_caller{Playback handle on success (release with `mc_playback_destroy()`)}
 */
typedef void (MC_CALL* mc_playback_remote_access_fn)(void* user_data, mc_result result, mc_playback* playback);

/**
 * Read the current state on the context dispatcher. Do not block this thread.
 *
 * @lifetime_callback{Playback state and track}
 */
typedef void (MC_CALL* mc_playback_remote_state_fn)(
    void* user_data, const mc_playback_state* state, const mc_track_ref* track);

/**
 * Host functions a remote can use to read state and request playback changes.
 * The host owns the table and its context until the remote is destroyed.
 * Equalizer and output calls run on the dispatcher. Workers wait for the result
 * and can receive MC_ERROR_BUSY while the dispatcher joins a remote.
 */
struct mc_plugin_playback_service {
    /** Size in bytes. Initialize with MC_PLUGIN_PLAYBACK_SERVICE_DEFAULT. */
    uint32_t struct_size;

    /** Pass this host-supplied pointer unchanged to each function in this table. */
    void* context;

    /**
     * Read playback state on the context dispatcher. A worker waits until the callback returns. The playback state
     * and track passed to `read` are valid until that callback returns.
     *
     * @thread_any
     */
    mc_result (MC_CALL* read_state)(void* context, mc_playback_remote_state_fn read, void* user_data);

    /**
     * Queue a playback command from any thread after `start()` begins and
     * before the remote stops. Use with_playback_async for an absolute seek.
     *
     * The context dispatcher calls `completion` once for each accepted command.
     * This function never calls it inline. If you submit from a worker, the
     * callback can run before this function returns. Set up user_data before
     * calling and keep it valid until the callback returns.
     *
     * A rejected command gets no callback. During shutdown, an accepted
     * command that is cancelled gets MC_ERROR_CANCELLED in its callback.
     *
     * @retval MC_OK The host accepted the command.
     * @retval MC_ERROR_QUEUE_FULL The queue is full.
     * @retval MC_ERROR_CANCELLED The remote has not started or is stopping.
     *
     * @thread_any
     */
    mc_result (MC_CALL* control_async)(void* context, mc_playback_command command,
        mc_playback_remote_completion_fn completion, void* user_data);

    /**
     * Set volume to a finite fraction from zero to one. The same admission, callback,
     * and cancellation rules apply as for control_async.
     * @thread_any
     */
    mc_result (MC_CALL* set_volume_async)(void* context, double volume,
        mc_playback_remote_completion_fn completion, void* user_data);

    /**
     * Ask the host to give your callback an owned playback handle on the context dispatcher.
     * Use the handle from any ordinary thread to read or edit the queue. Stopping
     * the remote cancels calls waiting for its dispatcher. On success, the host calls `completion`
     * exactly once, even if the remote stops. The callback can run before a
     * worker submitting the request returns. Keep user_data valid through
     * the callback. A rejected request gets no callback.
     *
     * @retval MC_ERROR_QUEUE_FULL The queue shared with `control_async()` is full.
     *
     * @thread_any
     */
    mc_result (MC_CALL* with_playback_async)(void* context, mc_playback_remote_access_fn completion, void* user_data);

    /**
     * Read the host's equalizer. Returns MC_ERROR_UNSUPPORTED if unavailable.
     * @thread_any
     */
    mc_result (MC_CALL* get_equalizer_state)(void* context, mc_equalizer_state* state);

    /**
     * Enable or bypass the host's equalizer without changing the gains.
     * @thread_any
     */
    mc_result (MC_CALL* set_equalizer_enabled)(void* context, bool enabled);

    /**
     * Set MC_EQUALIZER_BAND_COUNT gains in dB, each between -20 and +20.
     * @thread_any
     */
    mc_result (MC_CALL* set_equalizer_gains)(void* context, const double* gains, size_t count);

    /**
     * Read the current driver, device and transport on the dispatcher before returning.
     * @lifetime_callback{Configuration and its strings}
     * @thread_any
     */
    mc_result (MC_CALL* read_output_configuration)(
        void* context, mc_output_configuration_fn read, void* user_data);

    /**
     * List devices for a driver without selecting it. The dispatcher calls read before returning.
     * @lifetime_callback{Configuration and its strings}
     * @thread_any
     */
    mc_result (MC_CALL* read_output_driver_configuration)(
        void* context, const char* driver, mc_output_configuration_fn read, void* user_data);

    /**
     * Select a driver and device together. An empty device ID selects the default.
     * @thread_any
     */
    mc_result (MC_CALL* configure_output)(void* context, const char* driver, const char* device_id);

    /**
     * Request that local playback apply the current audio settings.
     * @thread_any
     */
    mc_result (MC_CALL* reload_output)(void* context);
};

/** Initial values for the playback service table. */
#define MC_PLUGIN_PLAYBACK_SERVICE_DEFAULT \
    { sizeof(mc_plugin_playback_service), NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL }

/** Data for mc_plugin_playback_event. Check the event type before reading a field. */
typedef union mc_plugin_playback_event_payload {
    /** For MC_PLAYBACK_CHANGED_TRACK, the current track or NULL. Valid only during the callback. */
    const mc_track_ref* track;
} mc_plugin_playback_event_payload;

/** One playback change reported to the remote. */
typedef struct mc_plugin_playback_event {
    /** Part of playback that changed. Defaults to MC_PLAYBACK_CHANGED_TRACK. */
    mc_playback_event_type event;

    /** Playback state when the host reports the change. */
    mc_playback_state playback;

    /** Data for this event type. */
    mc_plugin_playback_event_payload payload;
} mc_plugin_playback_event;

/** Initial values for a playback event. */
#define MC_PLUGIN_PLAYBACK_EVENT_DEFAULT \
    { MC_PLAYBACK_CHANGED_TRACK, MC_PLAYBACK_STATE_DEFAULT, { NULL } }

/** Identifies the local library change sent to a playback remote. */
typedef enum mc_plugin_library_event_type MC_ENUM_BASE {
    MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED = 0 /**< A saved playlist changed. */
} mc_plugin_library_event_type;
MC_CHECK_ENUM(mc_plugin_library_event_type);

/** Read the field selected by mc_plugin_library_event.type. */
typedef union mc_plugin_library_event_payload {
    /** For MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED, the host owns the change until the callback returns. */
    const mc_playlist_event* playlist;

    /** Reserved for future event types. */
    uint64_t reserved;
} mc_plugin_library_event_payload;

/** One change in the local library served by the remote. Ignore unknown types. */
typedef struct mc_plugin_library_event {
    /** Size in bytes. Initialize with MC_PLUGIN_LIBRARY_EVENT_DEFAULT. */
    uint32_t struct_size;

    /** Kind of change. Defaults to MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED. */
    mc_plugin_library_event_type type;

    /** Data for this change. The host owns all pointers until the callback returns. */
    mc_plugin_library_event_payload payload;
} mc_plugin_library_event;

/** Initial values for a library event. */
#define MC_PLUGIN_LIBRARY_EVENT_DEFAULT \
    { sizeof(mc_plugin_library_event), MC_PLUGIN_LIBRARY_PLAYLIST_CHANGED, { NULL } }

/**
 * Functions a remote implements to receive playback changes, for example to
 * handle media keys or serve requests from a remote app. The host stops and
 * joins the remote before releasing its services.
 */
typedef struct mc_playback_remote_vtable {
    /** Size in bytes. Initialize with MC_PLAYBACK_REMOTE_VTABLE_DEFAULT. */
    uint32_t struct_size;

    /**
     * Destroy the instance after its workers and playback service callbacks finish.
     * Callbacks posted to the module dispatcher may still be pending.
     *
     * @thread_dispatcher
     */
    void (MC_CALL* destroy)(void* instance);

    /**
     * Receive a change on the context dispatcher. Do not block this thread.
     *
     * @lifetime_callback{Event and its track}
     *
     * @thread_dispatcher
     */
    void (MC_CALL* changed)(void* instance, const mc_plugin_playback_event* event);

    /**
     * Receive a change to the queue contents or order on the context dispatcher.
     * Do not block this thread.
     *
     * @thread_dispatcher
     */
    void (MC_CALL* queue_changed)(void* instance);

    /**
     * Start the remote on the context dispatcher once playback is ready. Do not wait
     * here for a playback command to finish. If startup fails,
     * the host must still be able to call `request_stop()` and `join()`.
     *
     * @thread_dispatcher
     */
    mc_result (MC_CALL* start)(void* instance, mc_error** error);

    /**
     * Stop accepting work, disconnect external callbacks, and wake workers.
     * Each remote must do this even if other remotes are still running.
     * Return without waiting for workers. The host cancels pending commands
     * before calling `join()`.
     *
     * @thread_dispatcher
     */
    void (MC_CALL* request_stop)(void* instance);

    /**
     * Wait for workers and callbacks to finish. None may run after this returns.
     *
     * @thread_dispatcher
     */
    mc_result (MC_CALL* join)(void* instance, mc_error** error);

    /**
     * Optionally receive committed changes to the local library, even when the application
     * selects another library. Ignore unknown event types. Do not block the dispatcher.
     *
     * @lifetime_callback{Event and its payload}
     *
     * @thread_dispatcher
     */
    void (MC_CALL* library_changed)(void* instance, const mc_plugin_library_event* event);
} mc_playback_remote_vtable;

/** Initial values for the remote function table. */
#define MC_PLAYBACK_REMOTE_VTABLE_DEFAULT { sizeof(mc_playback_remote_vtable), NULL, NULL, NULL, NULL, NULL, NULL, NULL }

/** A plugin registers this table during initialization. When playback is ready,
 * musikcore calls `create()` to make the controller that handles commands from the plugin's
 * interface, such as desktop media keys or a network client. */
typedef struct mc_playback_remote_factory {
    /** Size in bytes. Initialize with MC_PLAYBACK_REMOTE_FACTORY_DEFAULT. */
    uint32_t struct_size;

    /** Plugin-owned factory data, or NULL. */
    void* context;

    /** Functions for the created instance. Keep the table valid until the instance is destroyed. */
    const mc_playback_remote_vtable* instance_api;

    /**
     * Create the remote. The host passes an empty output slot. Leave it empty
     * on failure. Start workers and callbacks only when the host calls `start()`.
     *
     * @thread_dispatcher
     */
    mc_result (MC_CALL* create)(
        void* context, const mc_plugin_services* services, void** out_instance, mc_error** error);
} mc_playback_remote_factory;

/** Initial values for the remote factory. */
#define MC_PLAYBACK_REMOTE_FACTORY_DEFAULT { sizeof(mc_playback_remote_factory), NULL, NULL, NULL }

/** @} */

#ifdef __cplusplus
}
#endif
#endif
