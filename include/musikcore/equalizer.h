#ifndef MUSIKCORE_EQUALIZER_H
#define MUSIKCORE_EQUALIZER_H

#include <musikcore/context.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_equalizer
 * @{
 */

/** @ingroup c_equalizer */
enum {
    MC_EQUALIZER_BAND_COUNT = 18 /**< Number of equalizer frequency bands. */
};

/** The center frequency and gain of one equalizer band. */
typedef struct mc_equalizer_band {
    /** Center frequency in Hz. */
    uint32_t frequency;
    /** Gain in decibels. */
    double gain;
} mc_equalizer_band;

/** The enabled setting and current gains for all bands. */
typedef struct mc_equalizer_state {
    /** Whether equalization is enabled. */
    bool enabled;
    /** Bands ordered by ascending center frequency. */
    mc_equalizer_band bands[MC_EQUALIZER_BAND_COUNT];
} mc_equalizer_state;

#define MC_EQUALIZER_STATE_DEFAULT { false, { { 0, 0.0 } } }

/**
 * Read the enabled setting and all band gains. Initialize state with MC_EQUALIZER_STATE_DEFAULT. A
 * worker waits for the dispatcher. Returns MC_ERROR_UNSUPPORTED if no equalizer is available and
 * MC_ERROR_BUSY if the dispatcher is waiting for a worker to finish. On failure, state is unchanged.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_equalizer_get_state(const mc_context* context, mc_equalizer_state* state);

/**
 * Enable or bypass equalization without changing the stored band gains.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_equalizer_set_enabled(const mc_context* context, bool enabled);

/**
 * Supply exactly MC_EQUALIZER_BAND_COUNT finite gains between -20 and +20 dB.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_equalizer_set_gains(
    const mc_context* context, const double* gains, size_t count);

/** Identifies the notification sent to the listener. */
typedef enum mc_equalizer_event_type MC_ENUM_BASE {
    MC_EQUALIZER_CHANGED /**< The equalizer changed. Read the current settings. */
} mc_equalizer_event_type;
MC_CHECK_ENUM(mc_equalizer_event_type);

/** Data for mc_equalizer_event. Check the event type before reading a field. */
typedef union mc_equalizer_event_payload {
    uint64_t reserved; /**< No additional data for the current event types. */
} mc_equalizer_event_payload;

/**
 * The equalizer changed. Read the current settings.
 * Ignore unknown event types. Copy any data you need after the callback returns.
 * @lifetime_callback{Event and its payload}
 */
typedef struct mc_equalizer_event {
    uint32_t struct_size; /**< Size of this event in bytes. */
    mc_equalizer_event_type type; /**< Which change occurred. */
    mc_equalizer_event_payload payload; /**< Data for this event type. */
} mc_equalizer_event;

/** Initial values for mc_equalizer_event. */
#define MC_EQUALIZER_EVENT_DEFAULT \
    { sizeof(mc_equalizer_event), MC_EQUALIZER_CHANGED, { 0 } }

/** Receive an event on the context dispatcher. */
typedef void (MC_CALL *mc_equalizer_changed_fn)(void* user_data, const mc_equalizer_event* event);

/**
 * Watch for equalizer changes. Read the current settings when the callback runs.
 * The context dispatcher calls each listener independently. Pass the address of a null handle.
 * @owner_caller{Subscription, release with mc_unregister_listener()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_equalizer_register_listener(
    mc_context* context, mc_equalizer_changed_fn callback, void* user_data, mc_subscription** out_subscription);

/** @} */

#ifdef __cplusplus
}
#endif
#endif
