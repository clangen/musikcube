# Playback integration test audit

Two macOS CI runs exposed three missing playback transitions. They used three different outputs. Each failure establishes what the observer last saw. None of the three logs records enough intermediate state to attribute the failure to a single component. [Crossfade and CoreAudio run](https://github.com/clangen/musikcube/actions/runs/47233010251/job/144704744836) · [Remote audio run](https://github.com/clangen/musikcube/actions/runs/47248566046/job/144758052305)

## Crossfade UI

The contract is visible in the terminal. Enter must show buffering with the selected track's metadata. Once the device plays the first buffer, the screen must show playing. Pause, resume and stop must each update the same screen. This scenario exercises crossfade startup with one track. Separate PCM integration tests exercise the overlap between tracks.

The old fixture released its clock through a socket and depended on a later clock tick. The driver had no acknowledgment that the fixture completed a buffer. Its counter also counted cancelled buffers. The rewritten scenario holds an actual queued buffer until the PTY shows buffering, releases just that buffer, and waits for both the completion acknowledgment and the playing screen. Holding subsequent PCM keeps the track available for the remaining controls.

On failure, read the output handshake alongside the screen history. If the handshake never starts, investigate PCM admission and the fixture connection. If completion succeeds and the screen stays at buffering, inspect the mixer and the decoder worker. The crossfade input checks audible position using a try-lock, and its queue-space wait checks whether the next block fits. A missed position observation with only one device completion is a plausible startup stall. The original log does not establish that it occurred. The macOS failure artifact includes a sample of the app threads when the app is still running. [Scenario](../../tests/ui/scenarios/transport.js) · [Crossfader](../../src/musikcore/audio/Crossfader.cpp)

### Pending audio at a crossfade

The mixer can hand a block to the output just before a fade begins. If the
device is busy, the next block can already be waiting in the outgoing track's
input. Dropping the pending write skips 2,048 frames in the reproduction,
about 43 ms at 48 kHz. The mixer now accepts that write while the source
remains the outgoing input. `overlapping_write_pcm` checks the order with
two distinct sample values. `replaced_write_pcm` checks that revoking the
source still discards the pending write.

## CoreAudio output

The native checks exercise device discovery, PCM ownership, clock reporting, drain, stop and format changes. The public player then plays, pauses, resumes, seeks to the last second, finishes, restarts and shuts down on a live device. Each command that expects a state transition must receive a fresh callback. Dispatch and the latched host notification handle either ordering between the worker signal and the test going to sleep.

In the [AVIODevice failure](https://github.com/clangen/musikcube/actions/runs/50421250270/job/155571842615),
the seek was no longer pending. The device took only 3,072 frames in about
3.5 seconds between samples while the writer added 4,096. Both samples show
a nearly full ring. The rounded position of 59 seconds alone cannot show
whether rendering progressed. This URI player does not wait for a final drain.

Previously, a seek immediately after resume stopped, reset and restarted the
same Audio Unit. A running seek now discards queued samples without that
second restart. The original slowdown has not been attributed conclusively
to the restart. Keep the same hardware test deadline and compare the callback
counts, requested frames and ring reads in both timeout snapshots.

A separate physical device test showed regular 512-frame pulls at 48 kHz
while the timestamp for the first frame was 18.5 seconds in the future.
This delayed drain and stalled the estimated playback position. The render
test now covers both this discontinuity and a legitimate 200 ms lead.

The same device reported a presentation time 2,131 seconds ahead through
PortAudio, with a reported stream latency of 11 ms. Both plugins reject
estimates over five seconds. CoreAudio uses one callback period as its
fallback. PortAudio uses the stream latency and treats a successful device
drain as confirmation that the last scheduled frame has played.

Use the last phase, command result, callback history, wake counts and thread sample together. A worker blocked in output admission points to a different investigation from a worker that already finished while the callback stayed stale. A snapshot taken after sampling can include progress made during the sample. The independent watchdog also samples synchronous calls that never return to the test's state wait. [Hardware test](../../tests/integration/plugins/coreaudio-output.cpp) · [Player](../../src/musikcore/audio/Player.cpp) · [CoreAudio implementation](../../src/plugins/coreaudioout/CoreAudioOut.cpp)

### Investigating a hitch

With runtime logging enabled, pause or stop after a hitch and look for
`CoreAudio` in `log.txt`. The summary covers playback since preparation
or the preceding pause. It contains no track names or samples.

- **Underrun frames** count silence inserted between blocks of supplied
  audio. Startup silence and a final partial buffer do not count.
- **Maximum callback lateness** measures how far a pull arrived after the
  preceding buffer's expected duration. A late pull with a full ring points
  to a different problem from a decoder that cannot supply frames in time.
- **Implausible timestamps** count presentation times more than five seconds
  ahead. A clock error can affect timing even when every pull was filled.

The plugin logs a summary if it observed an underrun, a rejected future
timestamp or at least 20 ms of callback lateness. These measurements end
at the Audio Unit and cannot establish what reached the speakers.

## Remote audio

### Local controls before connecting

The failed pause runs during the local playback controls, before the test selects the loopback remote library. Its output is Null Output. The remainder of the test exercises output reload, transport switching, server commands, remote library reads and actual decoded playback. Timing that entire test includes work after the failing assertion.

The old setup applied settings to the selected output. That schedules a reload with a 500 ms debounce. The pause assertion then dispatched pending work before inspecting the snapshot. That allowed a reload to stop and replace the player between the command and the observation. Gapless pause updates playback state synchronously on success. At the service boundary a pause on an already inactive transport can also succeed as a no-op. The historical log records neither the immediate snapshot nor whether a reload ran in that interval. [Plugin settings](../../src/musikcore/api-impl/plugin/PluginRuntime.cpp) · [Reload and pause handling](../../src/musikcore/audio/LocalPlaybackService.cpp) · [Managed runtime test](../../tests/integration/musikcore/managed-runtime.cpp)

The revised test applies settings explicitly during the paused-reload checks and reads the local state immediately after each successful control. A busy control can wait for a returned device write before retrying. When the test needs to establish audible remote playback, it checks the public playback position after host or PCM completion events. A test build of Null Output exposes the write notification only to the harness. This preserves its paced write and the lock contention that the pause must handle. The test no longer samples the clock at 30 Hz.

A passing run still includes four output reloads and remote library operations. The four reloads exercise the real service debounce, which accounts for about two seconds. Those operations follow the pause that failed on CI. The five-second host wait is a failure deadline. It does not explain the duration of a passing pause.

### Pausing a streamed track before queue paging

The [later macOS failure](https://github.com/clangen/musikcube/actions/runs/50436912392/job/155623655955)
occurred after HTTP playback and the library switch. The queue edit had yet
to run. The track came from the server, but the local playback service still
controlled Null Output.

Holding a Null Output write open through the pause reproduced the failure.
The command returned `MC_ERROR_IN_FLIGHT` after the 100 ms control wait.
The original CI log omitted the return code, so this explains one way to
reach that assertion. Both pause checks now use the same local control
helper. It retries only `MC_ERROR_IN_FLIGHT` after a wakeup, reports retries
and checks the immediate state on success. A stalled write still fails
within the existing deadline.
