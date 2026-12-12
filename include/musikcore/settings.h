#ifndef MUSIKCORE_SETTINGS_H
#define MUSIKCORE_SETTINGS_H

#include <musikcore/setting_types.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_settings
 * @{
 */

/** Selects the settings store to read or update. @ingroup c_settings */
typedef enum mc_settings_scope MC_ENUM_BASE {
    MC_SETTINGS_APPLICATION, /**< Application preferences. */
    MC_SETTINGS_SESSION, /**< Saved session settings. */
    MC_SETTINGS_HOTKEYS /**< Keyboard shortcut settings. */
} mc_settings_scope;
MC_CHECK_ENUM(mc_settings_scope);

/** Inspect the setting value before returning. Copy text if you want to keep it. */
typedef void (MC_CALL *mc_setting_read_fn)(void* user_data, const mc_setting_value* value);

/** Receive one key. Its text is valid during this call. */
typedef void (MC_CALL *mc_setting_key_fn)(void* user_data, mc_string_view key);

/**
 * Read a setting using the fallback’s type. Missing or incompatible values use the fallback. Empty
 * stored text also uses a nonempty fallback. The callback runs before this call returns.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_read(mc_settings_scope scope, mc_string_view key,
    const mc_setting_value* fallback, mc_setting_read_fn read, void* user_data);

/**
 * Copy a batch into memory as one update. Later duplicate keys take precedence. A zero count is
 * valid. Invalid entries leave the store unchanged.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_write(mc_settings_scope scope,
    const mc_setting_entry* entries, size_t count);

/**
 * Persist the current store. Returns MC_ERROR_IO on a write failure.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_save(mc_settings_scope scope);

/**
 * Visit a snapshot of the store's keys. Each key is valid during its callback.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_list_keys(mc_settings_scope scope, mc_setting_key_fn read, void* user_data);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
