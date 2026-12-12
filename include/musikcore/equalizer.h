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
    /** Size in bytes. Initialize with MC_EQUALIZER_STATE_DEFAULT. */
    uint32_t struct_size;
    /** Whether equalization is enabled. */
    bool enabled;
    /** Bands ordered by ascending center frequency. */
    mc_equalizer_band bands[MC_EQUALIZER_BAND_COUNT];
} mc_equalizer_state;

#define MC_EQUALIZER_STATE_DEFAULT { sizeof(mc_equalizer_state), false, { { 0, 0.0 } } }

/**
 * Read the enabled setting and all band gains. Initialize state with MC_EQUALIZER_STATE_DEFAULT. A
 * worker waits for the dispatcher. Returns MC_ERROR_UNSUPPORTED if no equalizer is available and
 * MC_ERROR_BUSY if the dispatcher is waiting for a worker to finish. On failure, state is unchanged.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_equalizer_get_state(mc_equalizer_state* state);

/**
 * Enable or bypass equalization without changing the stored band gains.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_equalizer_set_enabled(bool enabled);

/**
 * Supply exactly MC_EQUALIZER_BAND_COUNT finite gains between -20 and +20 dB.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_equalizer_set_gains(const double* gains, size_t count);

/** Read the new settings when the context dispatcher reports a change. */
typedef void (MC_CALL *mc_equalizer_changed_fn)(void* user_data);

/**
 * Register from any ordinary thread. Dispatch coalesces updates. Pass NULL to remove the observer
 * and discard any queued update.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_context_set_equalizer_changed_callback(
    mc_context* context, mc_equalizer_changed_fn callback, void* user_data);

/** @} */

#ifdef __cplusplus
}
#endif
#endif
