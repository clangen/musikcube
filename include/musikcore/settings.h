#ifndef MUSIKCORE_SETTINGS_H
#define MUSIKCORE_SETTINGS_H

#include <musikcore/library.h>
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
    MC_SETTINGS_SESSION /**< Saved session settings. */
} mc_settings_scope;
MC_CHECK_ENUM(mc_settings_scope);

/** Handle to a settings store. */
typedef struct mc_settings_store mc_settings_store;

/**
 * Open an app-owned store under the data directory, in `apps/<name>.json`.
 * Use 1 to 96 lowercase ASCII letters, digits, dots, underscores or hyphens. Start and end with a
 * letter or digit. "remote-libraries" and Windows device names such as "con" are reserved on
 * all platforms. Handles opened with the same name share edits within this process. Save before
 * closing the last handle to persist changes.
 * Pass the address of a null handle. An occupied slot returns MC_ERROR_INVALID_ARGUMENT
 * and keeps its original handle.
 * @owner_caller{Store, release with mc_settings_close()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_open_named(const char* name, mc_settings_store** store);

/**
 * Open the application or session store.
 * Pass the address of a null handle. An occupied slot returns MC_ERROR_INVALID_ARGUMENT
 * and keeps its original handle.
 * @owner_caller{Store, release with mc_settings_close()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_open(mc_settings_scope scope, mc_settings_store** store);

/**
 * Release the handle and clear it. Finish any calls using this handle before closing it.
 * @thread_any
 */
MC_API void MC_CALL mc_settings_close(mc_settings_store** store);

/** Inspect the setting value before returning. Copy text if you want to keep it. */
typedef void (MC_CALL *mc_setting_read_fn)(void* user_data, const mc_setting_value* value);

/** Receive one key. Its text is valid during this call. */
typedef void (MC_CALL *mc_setting_key_fn)(void* user_data, const char* key);

/**
 * Read without changing the store. The callback receives the fallback for missing or
 * incompatible values and for empty text. Integers accept only whole numbers in the
 * int32_t range. Numbers accept integers and floating-point values. Booleans are
 * separate from numbers. The callback runs before this call returns.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_read(mc_settings_scope scope, const char* key,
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

/**
 * Read without changing the store. Uses the same type and fallback rules as
 * mc_settings_read(). The callback runs before this call returns.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_store_read(mc_settings_store* store, const char* key,
    const mc_setting_value* fallback, mc_setting_read_fn read, void* user_data);

/**
 * Copy a batch into memory as one update. Later duplicate keys take precedence. A zero count is
 * valid. Invalid entries leave the store unchanged.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_store_write(mc_settings_store* store,
    const mc_setting_entry* entries, size_t count);

/**
 * Persist the current store. Returns MC_ERROR_IO on a write failure.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_store_save(mc_settings_store* store);

/**
 * Visit a snapshot of the store's keys. Each key is valid during its callback.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_settings_store_list_keys(mc_settings_store* store, mc_setting_key_fn read, void* user_data);

/** One saved desktop connection. Strings are NUL-terminated UTF-8. */
typedef struct mc_saved_remote_library {
    int32_t id; /**< Unique positive library ID. Zero is reserved for Local. */
    const char* name; /**< Display name. Empty uses the host. */
    /** Required session options. Set struct_size with MC_REMOTE_SESSION_OPTIONS_DEFAULT.
     * Saved profiles use the same TLS mode for both ports and the default query limit. */
    const mc_remote_session_options* options;
    bool connect_local; /**< Resolve the local server settings at connection time. */
    bool control_playback; /**< Control playback on the server. */
    const char* session_layout; /**< Optional frontend JSON object keyed by database UUID. */
} mc_saved_remote_library;

/** The shared profile list and the subset to reconnect at startup. */
typedef struct mc_remote_library_settings {
    const mc_saved_remote_library* servers; /**< Saved profiles, including closed tabs. */
    size_t server_count; /**< Number of profiles. */
    const int32_t* tabs; /**< Open IDs in order, including Local (0). */
    size_t tab_count; /**< Number of open tabs. */
    int32_t selected; /**< One of the open IDs. */
    uint64_t revision; /**< Process-local token for detecting concurrent edits. */
} mc_remote_library_settings;

/** Copy the profiles and any needed fields before returning. */
typedef void (MC_CALL *mc_remote_library_settings_fn)(void* user_data, const mc_remote_library_settings* profiles);

/**
 * Read the desktop remote libraries. Pass a frontend name to include its session layouts
 * or NULL to omit layouts. A missing file yields only the Local tab. The callback runs
 * synchronously, outside the file lock. The library owns the arrays, options and strings.
 * Copy any data you need before the callback returns.
 * @lifetime_callback{The snapshot, arrays, options and strings}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_remote_library_settings_read(const char* frontend, mc_remote_library_settings_fn read,
    void* user_data);

/**
 * Atomically save the edited profiles using the same frontend as the read. Only the
 * revision changes on success. All input remains caller-owned until return.
 * Other frontends' layouts are preserved by ID.
 * @retval MC_ERROR_STALE_SNAPSHOT Reload before editing again.
 * @retval MC_ERROR_BUSY Another writer holds the file lock.
 * @retval MC_ERROR_INVALID_ARGUMENT A profile, tab list or argument was invalid.
 * @retval MC_ERROR_IO File access or credential protection failed.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_remote_library_settings_save(const char* frontend, mc_remote_library_settings* profiles);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
