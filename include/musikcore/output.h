#ifndef MUSIKCORE_OUTPUT_H
#define MUSIKCORE_OUTPUT_H

#include <musikcore/context.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_output
 * @{
 */

/** A device ID and display name for one output driver. */
typedef struct mc_output_device {
    /** Stable device identifier scoped to its driver. */
    const char* id;
    /** Display name for the device. */
    const char* name;
} mc_output_device;

/** Selects how playback moves between tracks. @ingroup c_output */
typedef enum mc_output_transport MC_ENUM_BASE {
    MC_OUTPUT_GAPLESS, /**< Play consecutive tracks without a gap. */
    MC_OUTPUT_CROSSFADE /**< Fade between tracks. */
} mc_output_transport;
MC_CHECK_ENUM(mc_output_transport);

/** The available drivers and devices and the current selection. */
typedef struct mc_output_configuration {
    /** Available driver names. */
    const char* const* drivers;
    /** Number of available drivers. */
    size_t driver_count;
    /** Effective driver name after applying fallback. */
    const char* selected_driver;
    /** Available devices for the effective driver. */
    const mc_output_device* devices;
    /** Number of available devices. */
    size_t device_count;
    /** Current default device. Empty fields indicate the system default. */
    mc_output_device selected_device;
    /** Configured playback transport. */
    mc_output_transport transport;
} mc_output_configuration;

/** Read the output configuration before returning. Copy any device IDs or names you want to keep. */
typedef void (MC_CALL *mc_output_configuration_fn)(void* user_data, const mc_output_configuration* configuration);

/**
 * Read the current output driver, device, and transport. The callback runs before this call returns.
 * A worker waits for the dispatcher. Returns MC_ERROR_UNSUPPORTED when output configuration is
 * unavailable.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_output_read_configuration(
    const mc_context* context, mc_output_configuration_fn read, void* user_data);

/**
 * Read a specific driver's devices without changing the active driver.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_output_read_driver_configuration(
    const mc_context* context, const char* driver, mc_output_configuration_fn read, void* user_data);

/**
 * Select a driver and device together. An empty device selects its default.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_output_configure(
    const mc_context* context, const char* driver, const char* device_id);

/**
 * Select an available driver by name. Unknown names return MC_ERROR_NOT_FOUND.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_output_select_driver(const mc_context* context, const char* driver);

/**
 * Select a device on the effective driver. An empty ID restores its default. Returns
 * MC_ERROR_NOT_FOUND if the driver changed or the device is unavailable.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_output_select_device(
    const mc_context* context, const char* driver, const char* device_id);

/**
 * Save the process-wide transport preference. Call mc_output_reload() on
 * the engine context to apply it to running playback.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_output_set_transport(mc_output_transport transport);

/**
 * Reapply local audio settings to running local playback engines. Each engine coalesces repeated
 * requests and restores the current track and position.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_output_reload(const mc_context* context);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
