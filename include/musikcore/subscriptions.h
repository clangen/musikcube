#ifndef MUSIKCORE_SUBSCRIPTIONS_H
#define MUSIKCORE_SUBSCRIPTIONS_H

#include <musikcore/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_events
 * @{
 */

/** Publishes events to registered callbacks. */
typedef struct mc_event_source mc_event_source;

/** Keeps one callback registered until disconnected. */
typedef struct mc_subscription mc_subscription;

/**
 * The publisher supplies the event. Inspect it before returning. The subscriber supplies
 * user_data. The callback must return normally.
 */
typedef void (MC_CALL *mc_event_fn)(void *user_data, const void *event);

/**
 * Creates a caller-owned source. The output slot must be initialized to null.
 * @owner_caller{Event source, release with mc_event_source_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_event_source_create(mc_event_source **out_source);

/**
 * Destroys the source and clears the slot. Wait for all source operations to finish first.
 * Existing subscriptions can still be destroyed separately.
 * @thread_any
 */
MC_API void MC_CALL mc_event_source_destroy(mc_event_source **source);

/**
 * Registers a callback and returns a caller-owned subscription. The output slot must be
 * initialized to null. Publish and subscribe may overlap. A callback can run before subscribe
 * returns. Wait for subscribe to return before accessing the output slot from another thread.
 * @owner_caller{Subscription, release with mc_subscription_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_event_source_subscribe(
    mc_event_source *source, mc_event_fn callback, void *user_data,
    mc_subscription **out_subscription);

/**
 * Delivers in registration order on the calling thread. Concurrent publishes may invoke the same
 * callback concurrently. The event may be null.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_event_source_publish(mc_event_source *source, const void *event);

/**
 * Disconnects and clears the slot. Outside a subscription callback this waits for callbacks
 * already selected for delivery, so release any locks they need first. Inside a callback
 * delivered by the C or C++ subscription APIs it skips the wait to prevent deadlocks. In that
 * case keep user_data alive until all callbacks already selected for delivery have finished.
 * Synchronize access to an individual handle slot separately.
 * @thread_any
 */
MC_API void MC_CALL mc_subscription_destroy(mc_subscription **subscription);

/**
 * Disconnect one subsystem listener and clear its handle. A null handle is safe.
 * You can unregister from inside your callback. On another thread, this waits
 * for the callback to finish. Release locks the callback needs before calling.
 * A listener registered after an event was queued does not receive that event.
 * @thread_any
 */
MC_API void MC_CALL mc_unregister_listener(mc_subscription** listener);

/** Callback invoked on the thread delivering the subscription. It must return normally. */
typedef void (MC_CALL *mc_subscription_delivery_fn)(void* data);

/** Run the callback synchronously during subscription delivery. A null callback is ignored.
 * @thread_any
 */
MC_API void MC_CALL mc_subscription_deliver(mc_subscription_delivery_fn callback, void* data);

/** Return nonzero while this thread is delivering a subscription callback. @thread_any */
MC_API int MC_CALL mc_subscription_delivery_active(void);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
