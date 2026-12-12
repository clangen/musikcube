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

/** Whether to query track lists asynchronously. */
#define MC_SETTING_KEY_ASYNC_TRACK_LIST_QUERIES "AsyncTrackListQueries"

/** API token used for AudD music recognition. */
#define MC_SETTING_KEY_AUDDIO_API_TOKEN "AuddioApiToken"

/** Whether the indexer writes a log. */
#define MC_SETTING_KEY_INDEXER_LOG_ENABLED "IndexerLogEnabled"

/** Number of threads used by the indexer. */
#define MC_SETTING_KEY_INDEXER_THREAD_COUNT "IndexerThreadCount"

/** Interval between indexer transactions. */
#define MC_SETTING_KEY_INDEXER_TRANSACTION_INTERVAL "IndexerTransactionInterval"

/** Time to wait for a playback track query, in milliseconds. */
#define MC_SETTING_KEY_PLAYBACK_TRACK_QUERY_TIMEOUT_MS "PlaybackTrackQueryTimeoutMs"

/** Whether to connect to the local daemon. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL "RemoteLibraryConnectLocal"

/** Hostname of the remote library server. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_HOSTNAME "RemoteLibraryHostname"

/** Port for remote library HTTP requests. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_PORT "RemoteLibraryHttpPort"

/** Whether to use TLS for remote library HTTP requests. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS "RemoteLibraryHttpTls"

/** Whether to accept an untrusted certificate for remote library HTTP requests. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS_ALLOW_UNTRUSTED_CERTIFICATE "RemoteLibraryHttpTlsAllowUntrustedCertificate"

/** Whether to allow a remote library connection when versions differ. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_IGNORE_VERSION_MISMATCH "RemoteLibraryIgnoreVersionMismatch"

/** Remote library latency timeout, in milliseconds. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_LATENCY_TIMEOUT_MS "RemoteLibraryLatencyTimeoutMs"

/** Password for the remote library server. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_PASSWORD "RemoteLibraryPassword"

/** Whether the user has dismissed the remote library TLS warning. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_TLS_WARNING_SUPPRESSED "RemoteLibraryTlsWarningSuppressed"

/** Requested bitrate for transcoded audio. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_BITRATE "RemoteLibraryTranscoderBitrate"

/** Whether to request transcoded audio from the remote library. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_ENABLED "RemoteLibraryTranscoderEnabled"

/** Requested format for transcoded audio. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_FORMAT "RemoteLibraryTranscoderFormat"

/** Whether the user has viewed the remote library settings. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_VIEWED "RemoteLibraryViewed"

/** Port for the remote library WebSocket connection. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT "RemoteLibraryWssPort"

/** Whether to use TLS for the remote library WebSocket connection. */
#define MC_SETTING_KEY_REMOTE_LIBRARY_WSS_TLS "RemoteLibraryWssTls"

/** Whether to remove missing files from the library. */
#define MC_SETTING_KEY_REMOVE_MISSING_FILES "RemoveMissingFiles"

/** Whether to resume playback on startup. */
#define MC_SETTING_KEY_RESUME_PLAYBACK_ON_STARTUP "ResumePlaybackOnStartup"

/** Whether to save the session on exit. */
#define MC_SETTING_KEY_SAVE_SESSION_ON_EXIT "SaveSessionOnExit"

/** Whether to sync the library on startup. */
#define MC_SETTING_KEY_SYNC_ON_STARTUP "SyncOnStartup"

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
