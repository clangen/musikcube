#ifndef MUSIKCORE_PLUGINS_H
#define MUSIKCORE_PLUGINS_H

#include <musikcore/settings.h>

#ifdef __cplusplus
extern "C" {
#endif

/* catalog row for a plugin directory entry. a binary skipped at discovery
has only its filename and saved enablement. use its filename to re-enable it. */
typedef struct mc_plugin_info {
    /* plugin ID, empty when the binary was skipped. */
    mc_string_view id;
    /* display name, empty when the binary was skipped. */
    mc_string_view name;
    /* plugin version, empty when the binary was skipped. */
    mc_string_view version;
    /* Binary filename within the plugin directory. */
    mc_string_view filename;
    /* saved enablement for the next session. toggling it does not load or unload the current binary. */
    bool enabled;
} mc_plugin_info;

typedef struct mc_plugin_setting {
    /* Setting key declared by the plugin. */
    mc_string_view key;
    /* Configured value, falling back to the plugin's default. */
    mc_setting_value value;
    /* Inclusive lower and upper limits for numeric values. */
    double minimum;
    double maximum;
    /* Decimal places to display for a numeric value. */
    int32_t precision;
    /* Allowed text choices. Null for unrestricted values. */
    const mc_string_view* choices;
    /* Number of choices. */
    size_t choice_count;
    /* Whether an unrestricted text setting accepts an empty edit. */
    bool allow_empty;
} mc_plugin_setting;

typedef void (MC_CALL *mc_plugin_info_fn)(void* user_data, const mc_plugin_info* plugin);
typedef void (MC_CALL *mc_plugin_setting_fn)(void* user_data, const mc_plugin_setting* setting);

/* List installed plugins, including disabled plugins. Plugin management accepts calls from
any ordinary thread while MC_SERVICE_PLUGINS is running. A worker waits for the runtime
dispatcher. Calls from workers can return MC_ERROR_BUSY while the dispatcher joins a plugin
worker. Each row and its strings are valid only during the callback. */
MC_API mc_result MC_CALL mc_plugins_list(mc_plugin_info_fn read, void* user_data);
/* Persist the enabled setting for the installed filename. Already-created
   plugin instances remain valid. */
MC_API mc_result MC_CALL mc_plugin_set_enabled(mc_string_view filename, bool enabled);
/* Read the plugin's exposed settings by ID. A missing schema returns
   MC_ERROR_UNSUPPORTED. Rows are borrowed for each callback. */
MC_API mc_result MC_CALL mc_plugin_read_settings(mc_string_view id, mc_plugin_setting_fn read, void* user_data);
/* validate every entry against the plugin schema before persisting the batch.
if any entry is invalid or a key is repeated, none are saved. */
MC_API mc_result MC_CALL mc_plugin_write_settings(mc_string_view id, const mc_setting_entry* entries, size_t count);

/* validate and persist a setting declared by the plugin's schema. */
MC_API mc_result MC_CALL mc_plugin_write_setting(mc_string_view id, const mc_setting_entry* entry);

/* Apply saved plugin settings. The selected audio output reloads asynchronously.
   Restarting a playback remote can join its workers. To request that restart
   from a worker, use mc_context_post_async() or the plugin's post_async()
   and call this function in the posted callback. A synchronous call from a
   worker returns MC_ERROR_BUSY for a playback remote because the worker
   waiting for the result could itself be joined. Saved settings survive a
   failed restart. Returns MC_OK when no live action is needed. */
MC_API mc_result MC_CALL mc_plugin_apply_settings(mc_string_view id);

#ifdef __cplusplus
}
#endif

#endif
