#ifndef MUSIKCORE_VISUALIZER_H
#define MUSIKCORE_VISUALIZER_H

#include <musikcore/context.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_visualizer
 * @{
 */

/** Read the list of names. The array and its strings are valid only during this callback. */
typedef void (MC_CALL *mc_visualizer_list_fn)(void* user_data, const mc_string_view* names, size_t count);

/**
 * Call from any ordinary thread. A worker waits for the runtime dispatcher. The list is ordered by
 * name and valid only during the callback. An empty runtime returns an empty list.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_visualizer_list(
    const mc_context* context, mc_visualizer_list_fn read, void* user_data);

/**
 * Show the visualizer at the given list index. Unknown indices return MC_ERROR_NOT_FOUND.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_visualizer_show(const mc_context* context, size_t index);

/**
 * Hide the open visualizer. Returns MC_ERROR_NOT_FOUND when none is visible.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_visualizer_hide(const mc_context* context);

/**
 * Report whether the selected visualizer is visible. Call from any ordinary thread.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_visualizer_is_visible(const mc_context* context, bool* out_visible);

/** @ingroup c_visualizer */
enum {
    MC_VISUALIZER_SPECTRUM_BINS = 256 /**< Number of bins in the spectrum. */
};

/**
 * Enable capture for the managed runtime. Disabled by default.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_visualizer_set_spectrum_enabled(const mc_context* context, bool enabled);

/**
 * Copy one FFT frame into a caller-owned array of at least MC_VISUALIZER_SPECTRUM_BINS floats. Bins
 * are separated by sample_rate_hz / 512 Hz, starting at DC. Values are dB above an -80 dBFS floor,
 * clamped to [0, 80]. The Nyquist bin is omitted. Returns MC_ERROR_NOT_FOUND until a frame is
 * available, and MC_ERROR_BUSY if the frame changes during the copy. Outputs are unchanged on
 * failure.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_visualizer_read_spectrum(
    const mc_context* context, float* bins, size_t capacity, uint32_t* sample_rate_hz);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
