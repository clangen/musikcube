#ifndef MUSIKCORE_INDEXER_H
#define MUSIKCORE_INDEXER_H

#include <musikcore/library.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_indexer
 * @{
 *
 * Pass a writable local library and the context that opened it. The context must
 * have MC_SERVICE_INDEXER enabled. Views of the same file share an indexer.
 * Changing the selected library does not redirect scans or notifications.
 */

/** Choose a normal scan or a metadata rebuild. */
typedef enum mc_indexer_scan MC_ENUM_BASE {
    MC_INDEXER_SCAN_ALL, /**< Scan configured directories and indexer sources. */
    MC_INDEXER_REBUILD = 2 /**< Read track metadata again and rescan all sources. */
} mc_indexer_scan;
MC_CHECK_ENUM(mc_indexer_scan);

/** Whether the local indexer is idle, scanning, stopping, or stopped. */
typedef enum mc_indexer_state MC_ENUM_BASE {
    MC_INDEXER_IDLE, /**< The indexer is ready for another scan. */
    MC_INDEXER_INDEXING, /**< A scan is in progress. */
    MC_INDEXER_STOPPING, /**< The indexer is shutting down. */
    MC_INDEXER_STOPPED /**< The indexer has stopped. */
} mc_indexer_state;
MC_CHECK_ENUM(mc_indexer_state);

/** Identifies the start, progress, or end of a scan. */
typedef enum mc_indexer_event_type MC_ENUM_BASE {
    MC_INDEXER_STARTED, /**< A scan has started. */
    MC_INDEXER_PROGRESS, /**< The scan has processed more items. */
    MC_INDEXER_FINISHED, /**< The scan finished normally. */
    MC_INDEXER_CANCELLED, /**< The scan ended after cancellation. */
    MC_INDEXER_FAILED /**< The scan failed. Read payload.result for the cause. */
} mc_indexer_event_type;
MC_CHECK_ENUM(mc_indexer_event_type);

/** Receive the configured directories. The paths are valid until this callback returns. */
typedef void (MC_CALL *mc_indexer_paths_fn)(void* user_data, const char* const* paths, size_t count);

/** Data for mc_indexer_event. Check the event type before reading a field. */
typedef union mc_indexer_event_payload {
    int updates; /**< Number of items processed so far for start, progress, finish and cancellation. */
    mc_result result; /**< Failure code for MC_INDEXER_FAILED. Earlier batches may have committed. */
    uint64_t reserved; /**< Reserves storage and alignment for future event types. Do not read. */
} mc_indexer_event_payload;

/**
 * A scan started, progressed, or ended. A failed database operation or a
 * source rollback fails the scan. Cancellation takes precedence. An unreadable
 * or unsupported media file can be skipped without failing the scan.
 * Ignore unknown event types. Copy any data you need after the callback returns.
 * @lifetime_callback{Event and its payload}
 */
typedef struct mc_indexer_event {
    uint32_t struct_size; /**< Size of this event in bytes. */
    mc_indexer_event_type type; /**< Which change occurred. */
    mc_indexer_event_payload payload; /**< Data for this event type. */
} mc_indexer_event;

/** Initial values for mc_indexer_event. */
#define MC_INDEXER_EVENT_DEFAULT \
    { sizeof(mc_indexer_event), MC_INDEXER_STARTED, { 0 } }

/** Receive an event on the context dispatcher. */
typedef void (MC_CALL *mc_indexer_event_fn)(void* user_data, const mc_indexer_event* event);

/**
 * Read the scan state for this library.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_get_state(
    const mc_context* context, const mc_library* library, mc_indexer_state* state);

/**
 * Read this library’s paths synchronously on the context dispatcher.
 * The library owns the paths until the callback returns.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_read_paths(
    const mc_context* context, const mc_library* library, mc_indexer_paths_fn read, void* user_data);

/**
 * Add a path and queue a scan if the path is new.
 * The caller owns the UTF-8 path until this call returns.
 * @retval MC_ERROR_STALE_SNAPSHOT Another writer changed the paths. Read them again before editing.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_add_path(
    mc_context* context, const mc_library* library, const char* path);

/**
 * Remove a path and queue a scan if the path was present.
 * The caller owns the UTF-8 path until this call returns.
 * @retval MC_ERROR_STALE_SNAPSHOT Another writer changed the paths. Read them again before editing.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_remove_path(
    mc_context* context, const mc_library* library, const char* path);

/**
 * Replace this library’s indexer paths and schedule one scan if the set changes.
 * An empty list removes all paths.
 * The caller owns the array and UTF-8 strings until this call returns.
 * @retval MC_ERROR_STALE_SNAPSHOT Another writer changed the paths. Read them again before editing.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_set_paths(
    mc_context* context, const mc_library* library, const char* const* paths, size_t count);

/**
 * Queue a scan with the library’s owning context. MC_OK accepts the request.
 * Pass NULL for the last three arguments if you do not need a result.
 *
 * For a result, supply both completion and out_request. Keep user_data valid
 * until completion runs once on the context dispatcher. Identical pending
 * scans can share work. Each accepted request gets its own ID and result.
 * Cancellation before a scan starts reports MC_ERROR_CANCELLED without a
 * scan event. Use mc_library_indexer_cancel() to stop the library’s scans.
 * An individual request is in flight once accepted. Context shutdown can
 * report MC_ERROR_OUTCOME_UNKNOWN for unfinished requests.
 *
 * On rejection, the request ID is zero and no callback runs.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_schedule(
    mc_context* context, const mc_library* library, mc_indexer_scan scan,
    mc_library_completion_fn completion, void* user_data, mc_request_id* out_request);

/**
 * Cancel this library’s active and pending scans. Changes already saved are kept.
 * The call may wait for a provider callback. An active scan reports MC_INDEXER_CANCELLED
 * once its workers finish. A new scan may already be running when that event arrives.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_cancel(
    mc_context* context, const mc_library* library);

/**
 * Observe this library’s activity, including scans started by other callers.
 * Use mc_library_indexer_schedule() with a callback to track one request.
 * Events arrive on the owning context dispatcher even when browsing
 * another tab. Progress samples may be combined or skipped. Shutdown
 * discards pending activity, including terminal events. Request completions
 * still run for accepted scans. Supply an empty output slot.
 * Keep user_data valid until unregistration.
 * @owner_caller{Subscription, release with mc_unregister_listener()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_indexer_register_listener(
    mc_context* context, const mc_library* library,
    mc_indexer_event_fn callback, void* user_data,
    mc_subscription** out_subscription);

#ifdef __cplusplus
}
#endif

/** @} */

#endif
