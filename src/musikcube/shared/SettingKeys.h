#pragma once

/* application preferences shared by the bundled clients. */
namespace musik { namespace appprefs {
    namespace keys {
        inline constexpr char AsyncTrackListQueries[] = "AsyncTrackListQueries";
        inline constexpr char AuddioApiToken[] = "AuddioApiToken";
        inline constexpr char CrossfadeDurationMs[] = "CrossfadeDurationMs";
        inline constexpr char DaemonExecutablePath[] = "DaemonExecutablePath";
        inline constexpr char DaemonRescanIntervalSeconds[] = "DaemonRescanIntervalSeconds";
        inline constexpr char IndexerLogEnabled[] = "IndexerLogEnabled";
        inline constexpr char IndexerThreadCount[] = "IndexerThreadCount";
        inline constexpr char IndexerTransactionInterval[] = "IndexerTransactionInterval";
        inline constexpr char PlaybackTrackQueryTimeoutMs[] = "PlaybackTrackQueryTimeoutMs";
        inline constexpr char RemoteLibraryConnectLocal[] = "RemoteLibraryConnectLocal";
        inline constexpr char RemoteLibraryTlsWarningSuppressed[] = "RemoteLibraryTlsWarningSuppressed";
        inline constexpr char RemoveMissingFiles[] = "RemoveMissingFiles";
        inline constexpr char ResumePlaybackOnStartup[] = "ResumePlaybackOnStartup";
        inline constexpr char SaveSessionOnExit[] = "SaveSessionOnExit";
        inline constexpr char ShowDotfiles[] = "ShowDotfiles";
        inline constexpr char SyncOnStartup[] = "SyncOnStartup";
    }

    inline constexpr int DefaultCrossfadeDurationMs = 1500;
    inline constexpr int MinCrossfadeDurationMs = 1;
    inline constexpr int MaxCrossfadeDurationMs = 65535;

    inline constexpr int CrossfadeDurationMs(int value) {
        return value >= MinCrossfadeDurationMs && value <= MaxCrossfadeDurationMs
            ? value
            : DefaultCrossfadeDurationMs;
    }
} }
