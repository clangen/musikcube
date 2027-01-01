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
 * Open an app-owned store in the data directory as `<name>.json`.
 * Use 1 to 96 lowercase ASCII letters, digits, dots, underscores or hyphens. Start and end with a
 * letter or digit. Reserved names include settings, session, plugins, playback, playback-session,
 * libraries, remote-libraries, names starting with plugin_ and Windows device names such as con.
 * Handles opened with the same name share edits within this process. Save before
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

/** The permanent default local library. Use this ID in tabs and selected. */
#define MC_DEFAULT_LOCAL_LIBRARY_ID 0

/** A saved server connection. All strings are NUL-terminated UTF-8. */
typedef struct mc_saved_remote_library {
    int32_t id; /**< Positive ID unique across all saved libraries, less than INT32_MAX. */
    const char* name; /**< Display name. Empty uses the host or “Local server” for a local connection. */
    /** Required session options. Set struct_size with MC_REMOTE_SESSION_OPTIONS_DEFAULT.
     * Saved servers use the same TLS mode for both ports and the default query limit. */
    const mc_remote_session_options* options;
    bool connect_local; /**< Resolve the local server settings at connection time. */
    bool control_playback; /**< Control playback on the server. */
} mc_saved_remote_library;

/** Scan preferences for one local library. Both options default to true. */
typedef struct mc_local_library_options {
    bool scan_on_startup; /**< Ask the host to scan this library when it opens at startup. */
    /** Remove missing tracks during a full scan. Cleanup requires exactly one
     * matching database among the default and saved local libraries. Unsaved
     * libraries keep missing tracks. Explicit path removals still apply. */
    bool remove_missing_files;
} mc_local_library_options;

/** Initial scan preferences for a new local library. */
#define MC_LOCAL_LIBRARY_OPTIONS_DEFAULT { true, true }

/**
 * One additional local library saved by a desktop application. The default
 * local library always has ID zero and needs no entry here.
 */
typedef struct mc_saved_local_library {
    int32_t id; /**< Positive ID unique across all saved libraries, less than INT32_MAX. */
    const char* name; /**< Nonempty NUL-terminated UTF-8 display name. */
    /** Absolute NUL-terminated UTF-8 path to the database directory.
     * Must be unique after lexical normalization. Saving does not resolve symlinks. */
    const char* directory;
    mc_local_library_options options; /**< Scan preferences for this entry, including when hidden. */
} mc_saved_local_library;

/**
 * All desktop libraries and the ordered tabs to open at startup.
 * Use this snapshot to edit local and remote libraries together. Display names
 * must be unique, ignoring ASCII case. “Local” is reserved for the default.
 * A saved library without a tab remains available in the settings editor.
 */
typedef struct mc_library_settings {
    const mc_saved_remote_library* servers; /**< Saved servers, including hidden ones. May be null when empty. */
    size_t server_count; /**< Number of entries in servers. */
    const mc_saved_local_library* locals; /**< Additional local libraries. May be null when empty. */
    size_t local_count; /**< Number of entries in locals. */
    const int32_t* tabs; /**< Open library IDs in order. Each ID may occur at most once. */
    size_t tab_count; /**< Number of open tabs. At least one tab must remain open. */
    int32_t selected; /**< ID of the selected tab. It must be present in tabs. */
    uint64_t revision; /**< Pass the revision from the last read or successful save to detect conflicts. */
    mc_local_library_options default_local; /**< Scan preferences for the default local library. */
} mc_library_settings;

/**
 * Inspect a snapshot. The core owns all arrays, options and strings.
 * Copy any data you need before returning.
 * @lifetime_callback{The snapshot and all referenced data}
 */
typedef void (MC_CALL *mc_library_settings_fn)(void* user_data, const mc_library_settings* settings);

/**
 * Read the shared library settings. The callback runs before this call returns,
 * outside the file lock. A missing file yields only the default local tab.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_settings_read(mc_library_settings_fn read, void* user_data);

/**
 * Save all libraries, open tabs and selection atomically. The caller owns the
 * arrays, options and strings and must keep them valid until this call returns.
 * Only the revision changes on success. Removing a library leaves its
 * database and music files intact. Saving settings never opens a library.
 * @retval MC_ERROR_STALE_SNAPSHOT Reload before editing again.
 * @retval MC_ERROR_BUSY Another writer holds the file lock.
 * @retval MC_ERROR_INVALID_ARGUMENT A library, tab list or argument was invalid.
 * @retval MC_ERROR_IO File access or credential protection failed.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_library_settings_save(mc_library_settings* settings);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
