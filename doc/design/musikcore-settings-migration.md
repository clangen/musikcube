# Moving musikcore settings into the applications

As of musikcube commit `1f4cffac3` and musikcore-bindings commit `5fa9041`, the 25 persisted setting names are private. Musikcore still reads several of them directly. This inventory describes a possible migration. The API changes below are proposals.

The TUI, daemon, and other hosts would read their saved preferences and pass values to the subsystem that uses them. Existing profiles could keep the same on-disk names. Each subsystem would supply defaults for omitted options and validate the values it accepts. [Current key list](../../src/musikcore/common/InternalSettingKeys.h)

## App behavior

| Setting | Current use and proposed change |
| --- | --- |
| `SyncOnStartup` | The TUI and daemon already decide whether to schedule a scan. Keep that decision at startup in each host. |
| `DaemonRescanIntervalSeconds` | Set this in the TUI’s advanced settings or in `settings.json` and restart `musikcubed`. For example, `3600` scans hourly. The default is `0` (disabled). The daemon skips intervals while the indexer is busy. Startup scans and manual scans via `SIGUSR1` work independently. Check the active interval with `musikcubed --status`. |
| `RemoteLibraryTlsWarningSuppressed` | The TUI records whether the user dismissed a warning. Keep it in the app. |
| `AsyncTrackListQueries` | The settings screen offers this toggle. The audit found no runtime reader. Confirm whether it still serves a purpose before removing it. |

## Lyrics

`AuddioApiToken` is read when looking up lyrics. The app could pass an optional token with the lookup. This would keep the credential’s lifetime and use local to the request. [Lyrics API](../../include/musikcore/online.h) · [AudD lookup](../../src/musikcore/support/Auddio.cpp)

## Indexing

| Setting | When the indexer uses it |
| --- | --- |
| `IndexerLogEnabled` | At construction, when deciding whether to open the log. |
| `IndexerThreadCount` | When starting file scan workers. |
| `IndexerTransactionInterval` | When sizing write batches and deciding when to commit and publish progress. |
| `RemoveMissingFiles` | When deciding whether to remove tracks whose files are missing. |

One indexer options struct could cover these settings. Install the initial options before indexer startup so logging takes effect. For later changes, use the current options when beginning a scan. Core also schedules scans internally, so options passed only to `mc_indexer_schedule()` would miss a path. Verify both an app-requested scan and an internally scheduled scan. [Indexer](../../src/musikcore/library/Indexer.cpp) · [Local library service](../../src/musikcore/library/LocalLibraryService.cpp)

## Playback

| Setting | Current use and proposed change |
| --- | --- |
| `CrossfadeDurationMs` | The playback service reads the duration when opening the first track after a stop. The TUI accepts 1–65,535 ms in Advanced Settings. Missing or invalid values use 1,500 ms. Keep the same duration for the mix point, gain changes and outgoing track timeout. |
| `PlaybackTrackQueryTimeoutMs` | The queue uses it when waiting for track metadata. Let the host supply an override. The TUI displays 5 seconds, but the queue defaults to 30 seconds when the key is absent. Decide which default to show before migrating. |
| `SaveSessionOnExit` | Despite the name, it gates both queue restoration at startup and saving at shutdown. Supply the policy before initializing local playback. Local-daemon mode could then suppress saving for its process without temporarily rewriting the shared preference. |
| `ResumePlaybackOnStartup` | When a queue is restored, this determines whether the selected track starts immediately or waits. Keep queue serialization and restoration in core. |

Check startup with a saved queue in both paused and playing modes, and verify that a TUI connected to the local daemon can exit without overwriting the daemon’s session. [Playback queue](../../src/musikcore/audio/PlaybackQueue.cpp) · [Local playback service](../../src/musikcore/audio/LocalPlaybackService.cpp) · [TUI settings](../../src/musikcube/tui/app/layout/SettingsLayout.cpp) · [Library mode](../../src/musikcube/tui/app/util/LibraryMode.cpp)

## Remote library

The public `mc_remote_session_create()` accepts connection options for an independent session. The TUI uses the managed remote library, which reads saved settings through `remoteOptionsFromSettings()` and can connect during startup. Reuse the options type, and give the host a way to configure the managed remote before its first connection and when the user applies edits. [Remote session API](../../include/musikcore/library.h) · [Managed library creation](../../src/musikcore/library/LibraryServices.cpp)

| Settings | What the host or API would need |
| --- | --- |
| `RemoteLibraryHostname`, `RemoteLibraryPassword`, `RemoteLibraryWssPort`, `RemoteLibraryHttpPort`, `RemoteLibraryWssTls`, `RemoteLibraryHttpTls`, `RemoteLibraryHttpTlsAllowUntrustedCertificate` | All seven have fields in `mc_remote_options`. The host can read the saved values and supply them together. |
| `RemoteLibraryLatencyTimeoutMs`, `RemoteLibraryIgnoreVersionMismatch` | Expose the timeout and version-check policy in the remote options. |
| `RemoteLibraryTranscoderEnabled`, `RemoteLibraryTranscoderFormat`, `RemoteLibraryTranscoderBitrate` | Let the host request transcoding with a format and bitrate. Preserve the existing behavior when transcoding is disabled. |
| `RemoteLibraryConnectLocal` | The host knows when local-daemon mode is active. It can derive the loopback address, ports, and password from the server settings and supply ordinary connection options. |
| `RemoteLibraryViewed` | Opening the TUI settings screen sets this flag. Core currently uses it to report whether the managed remote is configured. Decide what “configured” should mean to API callers before making the UI flag app-only. |

Verify ordinary remote startup, reconnect after editing settings, and local-daemon startup with nondefault server ports and a password. Exercise an independent remote session as well, since it has a separate creation path.

## Suggested order

Start with app-only behavior and lyrics. Then migrate indexing, playback, and finally the managed remote. For each subsystem, check startup with an existing profile and with the keys absent before deleting its reads from core. Update the bundled clients and bindings that configure the subsystem in the same step.
