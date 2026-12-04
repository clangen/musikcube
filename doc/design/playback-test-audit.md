# Playback integration test audit

Two macOS CI runs exposed three missing playback transitions. They used three different outputs. Each failure establishes what the observer last saw. None of the three logs records enough intermediate state to attribute the failure to a single component. [Crossfade and CoreAudio run](https://github.com/clangen/musikcube/actions/runs/47233010251/job/144704744836) · [Remote audio run](https://github.com/clangen/musikcube/actions/runs/47248566046/job/144758052305)

## Crossfade UI

The contract is visible in the terminal. Enter must show buffering with the selected track's metadata. Once the device plays the first buffer, the screen must show playing. Pause, resume and stop must each update the same screen. This scenario exercises crossfade startup with one track. Separate PCM integration tests exercise the overlap between tracks.

The old fixture released its clock through a socket and depended on a later clock tick. The driver had no acknowledgment that the fixture completed a buffer. Its counter also counted cancelled buffers. The rewritten scenario holds an actual queued buffer until the PTY shows buffering, releases just that buffer, and waits for both the completion acknowledgment and the playing screen. Holding subsequent PCM keeps the track available for the remaining controls.

On failure, read the output handshake alongside the screen history. If the handshake never starts, investigate PCM admission and the fixture connection. If completion succeeds and the screen stays at buffering, inspect the mixer and the decoder worker. The crossfade input checks audible position using a try-lock, and its queue-space wait checks whether the next block fits. A missed position observation with only one device completion is a plausible startup stall. The original log does not establish that it occurred. The macOS failure artifact includes a sample of the app threads when the app is still running. [Scenario](../../tests/ui/scenarios/transport.js) · [Crossfader](../../src/musikcore/audio/Crossfader.cpp)

## CoreAudio output

The native checks exercise device discovery, PCM ownership, clock reporting, drain, stop and format changes. The public player then plays, pauses, resumes, seeks to the last second, finishes, restarts and shuts down on a live device. Each command that expects a state transition must receive a fresh callback. Dispatch and the latched host notification handle either ordering between the worker signal and the test going to sleep.

CI observed position 59 of 60 seconds after submitting the seek. The player can return a pending seek target before the decoder applies it. A rejected decoder seek clears that target and can let playback continue at the old position. The new warning records this case. Also, CoreAudio has no native flush implementation. A seek closes the old Audio Unit and subsequent writes open a replacement. If the replacement stops rendering, the ring can fill and the writer can wait for space. The URI player's final-drain flag is disabled in this test.

Use the last phase, command result, callback history, wake counts and thread sample together. A worker blocked in output admission points to a different investigation from a worker that already finished while the callback stayed stale. A snapshot taken after sampling can include progress made during the sample. The independent watchdog also samples synchronous calls that never return to the test's state wait. [Hardware test](../../tests/integration/plugins/coreaudio-output.cpp) · [Player](../../src/musikcore/audio/Player.cpp) · [CoreAudio implementation](../../src/plugins/coreaudioout/CoreAudioOut.cpp)

## Remote audio

The failed pause runs during the local playback controls, before the test selects the loopback remote library. Its output is Null Output. The remainder of the test exercises output reload, transport switching, server commands, remote library reads and actual decoded playback. Timing that entire test includes work after the failing assertion.

The old setup applied settings to the selected output. That schedules a reload with a 500 ms debounce. The pause assertion then dispatched pending work before inspecting the snapshot. That allowed a reload to stop and replace the player between the command and the observation. Gapless pause updates playback state synchronously on success. At the service boundary a pause on an already inactive transport can also succeed as a no-op. The historical log records neither the immediate snapshot nor whether a reload ran in that interval. [Plugin settings](../../src/musikcore/api-impl/plugin/PluginRuntime.cpp) · [Reload and pause handling](../../src/musikcore/audio/LocalPlaybackService.cpp) · [Managed runtime test](../../tests/integration/musikcore/managed-runtime.cpp)

The revised test applies settings explicitly during the paused-reload checks and reads the local state immediately after each successful control. A busy control can wait for a returned device write before retrying. When the test needs to establish audible remote playback, it checks the public playback position after host or PCM completion events. A test build of Null Output exposes the write notification only to the harness. This preserves its paced write and the lock contention that the pause must handle. The test no longer samples the clock at 30 Hz.

A passing run still includes four output reloads and remote library operations. The four reloads exercise the real service debounce, which accounts for about two seconds. Those operations follow the pause that failed on CI. The five-second host wait is a failure deadline. It does not explain the duration of a passing pause.
