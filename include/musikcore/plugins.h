#ifndef MUSIKCORE_PLUGINS_H
#define MUSIKCORE_PLUGINS_H

#include <musikcore/context.h>
#include <musikcore/settings.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_plugins
 * @{
 */

/** A plugin directory entry. Use the filename to re-enable a skipped binary. */
typedef struct mc_plugin_info {
    const char* id; /**< Plugin ID, empty if skipped. */
    const char* name; /**< Display name, empty if skipped. */
    const char* version; /**< Plugin version, empty if skipped. */
    const char* filename; /**< Binary filename within the plugin directory. */
    bool enabled; /**< Saved enablement for the next session. */
} mc_plugin_info;

/** A plugin setting and the limits an editor should enforce. */
typedef struct mc_plugin_setting {
    const char* key; /**< Setting key declared by the plugin. */
    mc_setting_value value; /**< Configured value or the plugin's default. */
    double minimum; /**< Inclusive lower limit for numeric values. */
    double maximum; /**< Inclusive upper limit for numeric values. */
    int32_t precision; /**< Decimal places to display for a numeric value. */
    const mc_string_view* choices; /**< Allowed text choices. Null for unrestricted values. */
    size_t choice_count; /**< Number of choices. */
    bool allow_empty; /**< True for text with an empty or omitted default. Other text requires a value. */
} mc_plugin_setting;

/**
 * Receive one plugin directory entry on the dispatcher.
 * @lifetime_callback{The entry and its strings}
 */
typedef void (MC_CALL *mc_plugin_info_fn)(void* user_data, const mc_plugin_info* plugin);

/**
 * Receive one setting on the dispatcher.
 * @lifetime_callback{The setting and its strings and choices}
 */
typedef void (MC_CALL *mc_plugin_setting_fn)(void* user_data, const mc_plugin_setting* setting);

/**
 * List installed plugins, including disabled plugins. Calls read for each entry before returning.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_plugins_list(
    const mc_context* context, mc_plugin_info_fn read, void* user_data);

/**
 * Save whether to load the installed filename next session. Existing instances keep running.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_plugin_set_enabled(
    const mc_context* context, const char* filename, bool enabled);

/**
 * Read the plugin's settings by ID before returning. The plugin store remembers
 * defaults for missing keys and replaces empty text with a nonempty default.
 * A missing schema returns MC_ERROR_UNSUPPORTED.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_plugin_read_settings(
    const mc_context* context, const char* id, mc_plugin_setting_fn read, void* user_data);

/**
 * Validate and save settings together. An invalid entry or repeated key rejects the entire batch.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_plugin_write_settings(
    const mc_context* context, const char* id, const mc_setting_entry* entries, size_t count);

/**
 * Validate and save a setting declared by the plugin's schema.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_plugin_write_setting(
    const mc_context* context, const char* id, const mc_setting_entry* entry);

/**
 * Apply saved settings. The selected audio output reloads asynchronously.
 * Restarting a playback remote can join its workers, so a synchronous request
 * from a worker returns MC_ERROR_BUSY for a playback remote. Use mc_context_post_async()
 * to call this function on the dispatcher. Saved settings survive a failed restart.
 * Returns MC_OK when no live action is needed.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_plugin_apply_settings(const mc_context* context, const char* id);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
