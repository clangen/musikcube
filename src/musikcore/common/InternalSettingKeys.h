#pragma once

/* Names shared by musikcore and its bundled clients when reading saved settings. */
#define MC_SETTING_KEY_ASYNC_TRACK_LIST_QUERIES "AsyncTrackListQueries"
#define MC_SETTING_KEY_AUDDIO_API_TOKEN "AuddioApiToken"
#define MC_SETTING_KEY_CROSSFADE_DURATION_MS "CrossfadeDurationMs"
#define MC_SETTING_KEY_DAEMON_RESCAN_INTERVAL_SECONDS "DaemonRescanIntervalSeconds"
#define MC_SETTING_KEY_INDEXER_LOG_ENABLED "IndexerLogEnabled"
#define MC_SETTING_KEY_INDEXER_THREAD_COUNT "IndexerThreadCount"
#define MC_SETTING_KEY_INDEXER_TRANSACTION_INTERVAL "IndexerTransactionInterval"
#define MC_SETTING_KEY_PLAYBACK_TRACK_QUERY_TIMEOUT_MS "PlaybackTrackQueryTimeoutMs"
#define MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL "RemoteLibraryConnectLocal"
#define MC_SETTING_KEY_REMOTE_LIBRARY_HOSTNAME "RemoteLibraryHostname"
#define MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_PORT "RemoteLibraryHttpPort"
#define MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS "RemoteLibraryHttpTls"
#define MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS_ALLOW_UNTRUSTED_CERTIFICATE "RemoteLibraryHttpTlsAllowUntrustedCertificate"
#define MC_SETTING_KEY_REMOTE_LIBRARY_IGNORE_VERSION_MISMATCH "RemoteLibraryIgnoreVersionMismatch"
#define MC_SETTING_KEY_REMOTE_LIBRARY_LATENCY_TIMEOUT_MS "RemoteLibraryLatencyTimeoutMs"
#define MC_SETTING_KEY_REMOTE_LIBRARY_PASSWORD "RemoteLibraryPassword"
#define MC_SETTING_KEY_REMOTE_LIBRARY_TLS_WARNING_SUPPRESSED "RemoteLibraryTlsWarningSuppressed"
#define MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_BITRATE "RemoteLibraryTranscoderBitrate"
#define MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_ENABLED "RemoteLibraryTranscoderEnabled"
#define MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_FORMAT "RemoteLibraryTranscoderFormat"
#define MC_SETTING_KEY_REMOTE_LIBRARY_VIEWED "RemoteLibraryViewed"
#define MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT "RemoteLibraryWssPort"
#define MC_SETTING_KEY_REMOTE_LIBRARY_WSS_TLS "RemoteLibraryWssTls"
#define MC_SETTING_KEY_REMOVE_MISSING_FILES "RemoveMissingFiles"
#define MC_SETTING_KEY_RESUME_PLAYBACK_ON_STARTUP "ResumePlaybackOnStartup"
#define MC_SETTING_KEY_SAVE_SESSION_ON_EXIT "SaveSessionOnExit"
#define MC_SETTING_KEY_SYNC_ON_STARTUP "SyncOnStartup"

namespace musik { namespace core { namespace prefs {
    inline constexpr int DefaultCrossfadeDurationMs = 1500;
    inline constexpr int MinCrossfadeDurationMs = 1;
    inline constexpr int MaxCrossfadeDurationMs = 65535;

    inline constexpr int CrossfadeDurationMs(int value) {
        return value >= MinCrossfadeDurationMs && value <= MaxCrossfadeDurationMs
            ? value
            : DefaultCrossfadeDurationMs;
    }
} } }
