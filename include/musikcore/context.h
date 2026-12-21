#ifndef MUSIKCORE_CONTEXT_H
#define MUSIKCORE_CONTEXT_H

#include <musikcore/abi.h>
#include <musikcore/subscriptions.h>
#include <musikcore/log.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Owns the application’s services and delivers their callbacks. @ingroup c_context */
typedef struct mc_context mc_context;
typedef struct mc_library mc_library;

/** An owned handle to the selected playback session. @ingroup c_playback */
typedef struct mc_playback mc_playback;

/** Identifies an accepted request in its context. Zero means no request. @ingroup c_context */
typedef uint64_t mc_request_id;

/** Select where library audio plays. Local playback includes music streamed to this device.
 * @ingroup c_playback
 */
typedef enum mc_playback_destination MC_ENUM_BASE {
    MC_PLAYBACK_DESTINATION_LOCAL = 0, /**< Play through the local audio output. */
    MC_PLAYBACK_DESTINATION_REMOTE = 1 /**< Control playback on the connected server. */
} mc_playback_destination;
MC_CHECK_ENUM(mc_playback_destination);

/**
 * Select where playback commands go. For local playback, pass NULL for server_library. For remote
 * playback, pass a connected server library, or NULL to use the attached remote library or
 * configured server. A stale explicit library returns MC_ERROR_STALE_SNAPSHOT. Existing handles
 * follow the selection. Browsing another library leaves playback unchanged. Switching preserves the
 * running queue. When controlling a server, an embedded server accepts new tracks from its own local
 * library.
 *
 * A worker waits for the context dispatcher. An unbound context returns MC_ERROR_BUSY.
 *
 * @ingroup c_playback
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_configure_playback_destination(
    mc_context* context, mc_playback_destination destination, const mc_library* server_library);

/** @addtogroup c_library
 * @{
 */

/** Which library the context uses. */
typedef enum mc_library_kind MC_ENUM_BASE {
    MC_LIBRARY_LOCAL = 0, /**< Use the local library. */
    MC_LIBRARY_REMOTE = 1, /**< Use a library on a musikcube server. */
    MC_LIBRARY_NONE = 2 /**< No library is selected. */
} mc_library_kind;
MC_CHECK_ENUM(mc_library_kind);

/** Whether the selected library is available for requests. */
typedef enum mc_library_connection_state MC_ENUM_BASE {
    MC_LIBRARY_DISCONNECTED = 0, /**< The selected library is disconnected. */
    MC_LIBRARY_CONNECTING, /**< A connection attempt is in progress. */
    MC_LIBRARY_CONNECTED, /**< The selected library is connected. */
    MC_LIBRARY_AUTHENTICATION_FAILED /**< The server rejected the login. */
} mc_library_connection_state;
MC_CHECK_ENUM(mc_library_connection_state);

/** Why the most recent connection attempt failed. */
typedef enum mc_library_connection_error MC_ENUM_BASE {
    MC_LIBRARY_CONNECTION_OK = 0, /**< No connection error was reported. */
    MC_LIBRARY_CONNECTION_FAILED, /**< The connection attempt failed. */
    MC_LIBRARY_CONNECTION_CLOSED, /**< The connection was closed. */
    MC_LIBRARY_CONNECTION_INVALID_PASSWORD, /**< The server rejected the password. */
    MC_LIBRARY_CONNECTION_INCOMPATIBLE_VERSION /**< The client and server versions are incompatible. */
} mc_library_connection_error;
MC_CHECK_ENUM(mc_library_connection_error);

/** Operations a library supports. Combine the bits from mc_library_capability. */
typedef uint32_t mc_library_capabilities;

/** Capabilities of a library view, independent of its current connection. */
typedef enum mc_library_capability MC_ENUM_BASE {
    MC_LIBRARY_CAPABILITY_READ = 1u << 0, /**< Read tracks and metadata. */
    MC_LIBRARY_CAPABILITY_WRITE = 1u << 1, /**< Submit edits to ratings and playlists. */
    MC_LIBRARY_CAPABILITY_INDEX = 1u << 2, /**< Manage local scans through the owning context. */
    MC_LIBRARY_CAPABILITY_PLAYLIST_EVENTS = 1u << 3, /**< Observe playlist edits made through this library. */
    MC_LIBRARY_CAPABILITY_TRACK_PREDICATES = 1u << 4, /**< Discover selection rules and search by predicate. */
    MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS = 1u << 5 /**< Read smart playlist definitions. Edits also require WRITE. */
} mc_library_capability;
MC_CHECK_ENUM(mc_library_capability);

/** Describes a library view or the selection on a context. */
typedef struct mc_library_status {
    /** Library kind, including while disconnected. */
    mc_library_kind kind;
    /** Current connectivity of this library. */
    mc_library_connection_state state;
    /** Last remote connection error. */
    mc_library_connection_error error;
    /** True for an open handle or an explicitly selected library. For a host-configured
     * selection, indicates whether the host has local scan paths or remote settings. */
    bool configured;
    /** NUL-terminated UTF-8 remote endpoint, valid during the callback. Always non-null. Empty for a local library. */
    const char *endpoint;
    /** NUL-terminated UTF-8 server version, valid during the callback. Always non-null. Empty when unavailable. */
    const char *server_version;
    /** Supported operations on the view. Zero when the context has no open view.
     * Check state separately for connectivity. Ignore unknown bits. */
    mc_library_capabilities capabilities;
    /** Persistent UUID of the database, valid during the callback. Empty for a lazy
     * read-only view or an unavailable selection. Copies of a database share its UUID.
     * Use mc_library_is_same() to check whether live handles can exchange IDs. */
    const char* uuid;
} mc_library_status;

/** Inspect the status and its strings before this callback returns. */
typedef void (MC_CALL *mc_library_status_fn)(void *user_data, const mc_library_status *status);

/** Identifies the notification sent to the listener. */
typedef enum mc_library_event_type MC_ENUM_BASE {
    MC_LIBRARY_CHANGED /**< The library selection or connection status changed. */
} mc_library_event_type;
MC_CHECK_ENUM(mc_library_event_type);

/** Data for mc_library_event. Check the event type before reading a field. */
typedef union mc_library_event_payload {
    bool selection_changed; /**< For MC_LIBRARY_CHANGED, true if the selected library changed. */
    uint64_t reserved; /**< Reserves storage and alignment for future event types. Do not read. */
} mc_library_event_payload;

/**
 * The library selection or connection status changed.
 * Ignore unknown event types. Copy any data you need after the callback returns.
 * @lifetime_callback{Event and its payload}
 */
typedef struct mc_library_event {
    uint32_t struct_size; /**< Size of this event in bytes. */
    mc_library_event_type type; /**< Which change occurred. */
    mc_library_event_payload payload; /**< Data for this event type. */
} mc_library_event;

/** Initial values for a library status change with the same selection. */
#define MC_LIBRARY_EVENT_DEFAULT { sizeof(mc_library_event), MC_LIBRARY_CHANGED, { false } }

/** Receive an event on the context dispatcher. */
typedef void (MC_CALL *mc_library_changed_fn)(void* user_data, const mc_library_event* event);

/** @} */

/** @addtogroup c_context
 * @{
 */

/**
 * Signal the host loop promptly. May run on a worker or submitting thread. Do not dispatch, shut
 * down, or destroy the context from this hook.
 */
typedef void (MC_CALL *mc_wakeup_fn)(void *user_data);

enum {
    MC_TRACK_QUERY_DEFAULT_LIMIT = 100, /**< Default number of rows per query. */
    MC_TRACK_QUERY_MAX_LIMIT = 1000, /**< Default maximum number of rows per query. */
    MC_TRACK_QUERY_MAX_FIELDS = 64 /**< Default maximum number of metadata fields per query. */
};

enum {
    MC_CONTEXT_ENABLE_LOGGING = 2, /**< Enable runtime logging. */
    /**
     * Start with the local library without writing the saved selection or connecting the default
     * remote. Selecting remote/reconnecting opts in.
     */
    MC_CONTEXT_START_LOCAL = 4
};

/**
 * Services are selected once at creation. Prerequisites are added automatically: library and
 * plugins have none; indexing and playback each require library and plugins. Playback does not
 * require indexing.
 */
typedef uint32_t mc_services;

/** Combine these flags to choose the services available through the context. */
enum {
    MC_SERVICE_NONE = 0, /**< Start without managed services. */
    MC_SERVICE_LIBRARY = 1, /**< Enable library access. */
    MC_SERVICE_PLUGINS = 2, /**< Enable plugin discovery and loading. */
    MC_SERVICE_INDEXER = 4, /**< Enable local library indexing. */
    MC_SERVICE_PLAYBACK = 8, /**< Enable playback. */
    MC_SERVICE_ALL = MC_SERVICE_LIBRARY | MC_SERVICE_PLUGINS | MC_SERVICE_INDEXER | MC_SERVICE_PLAYBACK /**< Enable all managed services. */
};

/** Choose services, callbacks, and query limits. Initialize with MC_CONTEXT_OPTIONS_DEFAULT. */
typedef struct mc_context_options {
    /**
     * Size of this struct in bytes.
     */
    uint32_t struct_size;
    /**
     * Requested ABI version. Zero selects the current version.
     */
    uint32_t requested_abi_version;
    /**
     * Optional NUL-terminated UTF-8 provider directory, copied at creation; used when MC_SERVICE_PLUGINS is selected.
     * Discovery fixes it for the process; NULL or empty reuses that directory, or selects the host
     * default on first discovery.
     */
    const char *plugin_directory;
    /**
     * Optional MC_CONTEXT_* flags; zero uses normal startup. Logging requires at least one
     * service; START_LOCAL requires MC_SERVICE_LIBRARY after dependency expansion.
     */
    uint32_t flags;
    /**
     * Optional hook that signals the host loop. May run on a worker thread.
     */
    mc_wakeup_fn wakeup;
    /**
     * Caller-owned hook argument. Keep it valid until shutdown returns.
     */
    void *wakeup_user_data;
    /**
     * Default query row limit, capped by the maximum. Nonpositive uses
     * MC_TRACK_QUERY_DEFAULT_LIMIT.
     */
    int32_t track_query_default_limit;
    /**
     * Maximum query row limit. Nonpositive uses MC_TRACK_QUERY_MAX_LIMIT.
     */
    int32_t track_query_max_limit;
    /**
     * Maximum metadata field count. Nonpositive uses MC_TRACK_QUERY_MAX_FIELDS.
     */
    int32_t track_query_max_fields;
    /**
     * Optional observer of runtime diagnostics. Set MC_CONTEXT_ENABLE_LOGGING
     * to receive messages on the dispatcher. Null disables delivery.
     */
    mc_log_fn log;
    /**
     * Caller-owned observer argument. Keep it valid until shutdown returns.
     */
    void* log_user_data;
    /**
     * Requested MC_SERVICE_* bits, fixed for this context's lifetime. Defaults to MC_SERVICE_ALL
     * when options or this field are absent. Explicitly use MC_SERVICE_NONE for caller-owned
     * libraries and remote sessions, including playback control of an attached server. A zero-
     * filled full struct requests no local services. Any nonzero service selection
     * reserves the configured engine until mc_context_destroy(), including after shutdown.
     */
    mc_services services;
} mc_context_options;

#define MC_CONTEXT_OPTIONS_DEFAULT \
    { sizeof(mc_context_options), 0, NULL, 0, NULL, NULL, 0, 0, 0, NULL, NULL, MC_SERVICE_ALL }

/**
 * Null options use defaults. Callers own directory storage and may release it on return.
 * out_context is required. out_error is optional; initialize both supplied slots to null.
 * Occupied slots are rejected unchanged. Multiple MC_SERVICE_NONE contexts may coexist
 * with one context running the default services. A second default engine returns MC_ERROR_BUSY.
 * Use mc_library_open_local() to open independent libraries without a context.
 * @owner_caller{Context, release with mc_context_destroy()}
 * @owner_caller{Optional error, release with mc_error_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_create(
    const mc_context_options *options, mc_context **out_context, mc_error **out_error);

/**
 * Read the immutable service set, including automatic prerequisites. Remains available after
 * shutdown; it describes configuration rather than running state. Safe on any thread while
 * context remains alive. out_services is required.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_get_services(const mc_context* context, mc_services* out_services);

/**
 * Select a caller-owned library for later submissions. Browsing another library
 * keeps the current play queue and audio. A managed context accepts a
 * runtime library, a writable local library or a connected remote library and rejects null.
 * Use mc_context_select_library() to return to a configured library. Pass a read-only
 * library directly to queries on a managed context. Contexts without MC_SERVICE_LIBRARY
 * also accept read-only selections and allow null to clear the selection. Explicit
 * requests and retained handles keep their original library.
 *
 * Selecting the source of a saved session can restore an empty queue and resume
 * audio if enabled. Explicit local libraries verify saved tracks asynchronously.
 * Subscribe with mc_play_queue_register_listener() to observe the restored queue.
 * Stop or clear the queue to cancel a pending restore.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_set_library(mc_context* context, const mc_library* library);

/**
 * Return an owned library in an empty output slot. An empty selection returns
 * MC_ERROR_NOT_FOUND.
 * @owner_caller{Library handle, release with mc_library_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_get_library(const mc_context* context, mc_library** out_library);

/**
 * Select a host-configured library from any ordinary thread. Contexts without host-configured
 * libraries return MC_ERROR_UNSUPPORTED.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_select_library(mc_context* context, mc_library_kind kind);

/**
 * Reconnect the host-configured remote library using its current settings.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_reconnect_remote_library(mc_context* context);

/**
 * Read the current selection, including a configured server before it connects.
 * Use mc_library_read_status() for a specific library. The callback runs inline.
 * @lifetime_callback{Status and its strings}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_read_library_status(
    const mc_context* context, mc_library_status_fn read, void* user_data);

/**
 * Watch the library selection and connection status. The callback receives true when the selection changes.
 * The context dispatcher calls each listener independently. Pass the address of a null handle.
 * @owner_caller{Subscription, release with mc_unregister_listener()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_register_listener(
    mc_context* context, mc_library_changed_fn callback, void* user_data, mc_subscription** out_subscription);

/** @} */

/**
 * Open an owned handle for local playback or the selected server. Returns MC_ERROR_UNSUPPORTED if
 * neither is available. Releasing the handle leaves playback running.
 *
 * @ingroup c_playback
 * @owner_caller{Returned handle (release with `mc_playback_destroy()`)}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_get_playback(const mc_context* context, mc_playback** out_playback);

/** @addtogroup c_context
 * @{
 */

/**
 * Run ready callbacks on the dispatcher thread. Callbacks can submit and cancel requests.
 * Calling dispatch again from a callback returns MC_ERROR_BUSY. If the context has no services
 * and no dispatcher thread yet, the first call binds this thread. Later calls from a different
 * thread return MC_ERROR_WRONG_THREAD.
 * @thread_dispatcher
 */
MC_API mc_result MC_CALL mc_context_dispatch(mc_context *context);

/**
 * Wait for work, then run one dispatch pass. No wakeup hook is needed. A pass can
 * deliver several callbacks or none, so check your exit condition after each pass.
 * This binds an unbound dispatcher to the calling thread. Returns MC_ERROR_WRONG_THREAD
 * on another thread and MC_ERROR_BUSY during dispatch or after shutdown begins.
 * Do not hold locks needed by callbacks or call from a wakeup hook.
 * @thread_dispatcher
 */
MC_API mc_result MC_CALL mc_context_wait_and_dispatch(mc_context* context);

/** Bind an unbound context dispatcher to the calling thread without running any callbacks.
 * Returns MC_OK when this thread already owns the dispatcher. MC_ERROR_WRONG_THREAD means
 * another thread owns it and can receive work through mc_context_post_sync().
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_bind_dispatcher(mc_context* context);

/**
 * Queue a callback from any thread. On success it runs once, during dispatch or
 * at the start of shutdown. Its return value is ignored. Keep user_data alive
 * until the callback finishes. A worker's callback can run before this function
 * returns. A full queue returns MC_ERROR_QUEUE_FULL, and shutdown rejects new
 * posts with MC_ERROR_BUSY. A rejected callback never runs.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_post_async(mc_context* context, mc_dispatch_fn callback, void* user_data);

/**
 * Run a callback on the dispatcher thread and return its result. Calls from that
 * thread run inline. A worker waits until dispatch or shutdown runs its callback.
 * Keep the context alive until this returns. Do not wait while holding a lock
 * the dispatcher needs, or from a wakeup hook or real-time audio callback.
 * Returns MC_ERROR_BUSY before a dispatcher thread is bound, once shutdown begins,
 * or when the dispatcher has to join a plugin worker before it can run the call.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_post_sync(mc_context* context, mc_dispatch_fn callback, void* user_data);

/**
 * Dispatch work until the completion callback for this context's request has returned.
 * Other callbacks may run. MC_OK means delivery finished, including failure or cancellation.
 * Read the operation result in the callback. An already delivered request returns immediately.
 *
 * Pass the ID from a successful submission on this context. Zero returns MC_ERROR_INVALID_ARGUMENT.
 * An ID never issued here, including one from another context, returns MC_ERROR_NOT_FOUND.
 * The same thread and reentrancy rules apply as for mc_context_wait_and_dispatch().
 * A failed wait does not cancel the request. Keep callback data alive through delivery.
 * @thread_dispatcher
 */
MC_API mc_result MC_CALL mc_request_wait(mc_context* context, mc_request_id request);

/**
 * Selects cancellation if no terminal result exists. A mutation already submitted to its backend
 * returns MC_ERROR_IN_FLIGHT and still completes. A request from another context
 * returns MC_ERROR_NOT_FOUND and remains unaffected.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_request_cancel(mc_context *context, mc_request_id request);

/**
 * Use on the dispatcher thread outside callbacks. Returns MC_ERROR_BUSY during reentrant
 * dispatch and MC_ERROR_WRONG_THREAD on another thread after binding. Stops the managed runtime,
 * invalidates its playback handles, settles requests, and waits for context-owned work and
 * wakeup hooks to stop. Caller-owned sessions have their own lifetime.
 * If a fatal cleanup failure leaves a service unable to stop safely, musikcore
 * terminates the process before releasing resources still in use.
 * @thread_dispatcher
 */
MC_API mc_result MC_CALL mc_context_shutdown(mc_context *context);

/**
 * Shuts down on the dispatcher thread and clears the slot on success. Null is accepted. If
 * shutdown returns an error, the handle stays valid. Retry on the dispatcher thread outside
 * callbacks.
 * @thread_dispatcher
 */
MC_API mc_result MC_CALL mc_context_destroy(mc_context **context);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
