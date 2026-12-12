#ifndef MUSIKCORE_INDEXER_H
#define MUSIKCORE_INDEXER_H

#include <musikcore/context.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_indexer
 * @{
 */

/** Choose which sources to scan or request a rebuild. */
typedef enum mc_indexer_scan MC_ENUM_BASE {
    MC_INDEXER_SCAN_ALL, /**< Scan configured directories and indexer sources. */
    MC_INDEXER_SCAN_LOCAL, /**< Scan files in the configured directories. */
    MC_INDEXER_REBUILD /**< Read track metadata again and rescan all sources. */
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
typedef enum mc_indexer_event MC_ENUM_BASE {
    MC_INDEXER_STARTED, /**< A scan has started. */
    MC_INDEXER_PROGRESS, /**< The scan has processed more items. */
    MC_INDEXER_FINISHED, /**< The scan finished normally. */
    MC_INDEXER_CANCELLED /**< The scan ended after cancellation. */
} mc_indexer_event;
MC_CHECK_ENUM(mc_indexer_event);

/** Receive the configured directories. The paths are valid until this callback returns. */
typedef void (MC_CALL *mc_indexer_paths_fn)(void* user_data, const mc_string_view* paths, size_t count);

/** Receive a scan event. For progress and terminal events, updates counts the items processed. */
typedef void (MC_CALL *mc_indexer_event_fn)(void* user_data, mc_indexer_event event, int updates);

/**
 * Read the state of the local indexer. Calls from another thread wait for the context dispatcher.
 * A stopped runtime returns MC_ERROR_BUSY.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_indexer_get_state(const mc_context* context, mc_indexer_state* state);

/**
 * Read the configured directories before this call returns. Copy any paths you want to keep.
 * @lifetime_callback{Path array and strings}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_indexer_read_paths(
    const mc_context* context, mc_indexer_paths_fn read, void* user_data);

/**
 * Add a directory to the local indexer’s configured paths.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_indexer_add_path(mc_context* context, mc_string_view path);

/**
 * Remove a directory from the local indexer’s configured paths.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_indexer_remove_path(mc_context* context, mc_string_view path);

/**
 * Queue a scan and return. Observe MC_INDEXER_FINISHED or MC_INDEXER_CANCELLED to learn when the
 * scan ends.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_indexer_schedule(mc_context* context, mc_indexer_scan scan);

/**
 * Ask the active scan to stop and discard scans already queued. Changes already saved and tracks
 * not yet visited are kept. This call may wait for a provider callback, but returns without
 * waiting for scan workers. An active scan reports MC_INDEXER_CANCELLED once its workers finish. A
 * later scan may already be running when that event arrives.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_indexer_cancel(mc_context* context);

/**
 * Receive scan events on the context dispatcher. Several progress updates may arrive as one. Pass
 * NULL to remove the callback and discard pending events.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_indexer_set_callback(mc_context* context, mc_indexer_event_fn callback, void* user_data);

#ifdef __cplusplus
}
#endif

/** @} */

#endif
