# Test waits and playback frame thresholds

Two reviewers independently examined the full first-party test suite. The review covers the native unit and integration cases, fixtures and test runners, terminal UI scenarios, benchmarks, Android JVM and instrumentation tests, and test launches outside the main test tree. This is a source audit of this checkout. Platform-specific findings below do not imply a reproduced failure on that platform.

## Fixes implemented

- Playback capture now identifies the outgoing and incoming tracks by channel and signal. A polarity change in the replacement fixture marks the end of the passage checked for continuity, including across HTTP refill. The URI control test holds its source open and waits for the public playing state before injecting a device error.
- The six remote-plugin assertions dispatch pending owner callbacks, read the markers those callbacks wrote, then wait for the next host wake. The queue-full fixture samples the completion counter before submitting. If it times out it reports both accepted and completed commands.
- The Linux output test wakes on playback changes. The MPRIS test monitors both host work and D-Bus signals. DirectSound gates the paused drain while stop enters. Null Output observes admission so cancellation exercises a write that already owns the buffer.
- The indexer workload ends when the fixture scan finishes and the context closes. Its workload version changed because removing the idle interval changes the measured quantity. The Windows CPU benchmark starts measurement after observing the filtered screen.
- The PipeWire runner monitors sink publication and shares a startup deadline across its protocol probes. Service exit interrupts startup. The ConPTY harness retries cancellation of synchronous input under one shutdown deadline because cancellation can land between pipe reads.
- Android fake-server tests wait for Compose to dispatch pending work, then take the reply directly from its blocking queue. The profile test observes Room invalidations and checks the persisted hostname.

The tables below record the original findings and the observation each test needed.

## PCM capture

The macOS paused-crossfade seek failure stopped 3,840 frames short of a two-second quota. The test exited before checking whether the incoming track had already reached full gain. The new check wakes on captured PCM, inspects only new frames after the seek boundary, and succeeds on the expected right-channel amplitude with a silent left channel. It still asserts that the transport is playing. This also preserves a useful failure if the output stalls before the expected signal.

The failed-next-crossfade case also now watches the current track's signal while the next source is blocked and again after that source fails. The previous frame counter could advance during underrun silence. Both changes are in [playback-pcm.cpp](../../tests/integration/transport/playback-pcm.cpp).

| Audited site | Original wait | Required observation |
| --- | --- | --- |
| Paused crossfade replacement and manual gapless replacement setup | A quarter second of captured frames stands in for the first track starting. Captured frames can include silence. | Observe the outgoing track's PCM or the required transport state. |
| URI device control failure | A quarter second of frames precedes injecting a pause error. The assertion needs the public player to have reached playing. | Subscribe to the player and dispatch until playing, with a failure deadline. |
| HTTP manual replacement | Another quarter second of audible frames triggers the runner's “replacement audible” acknowledgment. The count alone does not identify the source. | Acknowledge the incoming track's distinctive right-channel signal. |
| Paused replacement and manual gapless replacement after onset | The one- and two-second windows also check for stale output, altered samples or underruns after replacement. | Preserve an interval with a defined end, such as a known fixture segment or a gated buffer boundary. The first good sample cannot establish continuity. |

## Native and runner waits

| Site | Original risk | Required observation |
| --- | --- | --- |
| [Linux output runtime](../../tests/integration/plugins/linux-output-runtime.cpp) | A 100 ms snapshot recheck can discover a state whose notification was lost. | Subscribe to player changes and use the latched host wake until the absolute deadline. |
| [Playback remote plugin tests](../../tests/integration/plugins/playback-remote.cpp) | Six loops reread a log after host wakes or a 100 ms timeout. A log marker and a host wake are independent events. | Have the fixture signal the milestone when it records it. Retain the log for ordering and failure diagnostics. |
| [MPRIS runtime](../../tests/integration/plugins/mpris-runtime.cpp) | One 50 ms recheck loop serves both playback state and D-Bus property visibility. | Use host notifications for playback and subscribe to D-Bus property changes before sending the triggering command. |
| [Indexer benchmark](../../tests/support/indexer-benchmark.cpp) | Thirty idle observations 100 ms apart add about three seconds to a successful measurement. | Observe completion of the submitted scan. Version the workload and rebaseline because the current benchmark explicitly includes that delay. |
| [PipeWire runner](../../tests/scripts/run-pipewire-output.js) | Three readiness loops sleep between CLI probes. Each command has its own timeout, so iteration count understates the maximum wait. The cleanup race also leaves losing timeout handles alive. | Observe service exit and registry publication. If startup needs CLI probes, give the entire operation one deadline. Cancel cleanup timers after child exit. |
| [Windows benchmark](../../tests/scripts/benchmark-windows.js) | A 400 ms settle delay assumes the filtered screen is idle. | Use a defined readiness observation or explicitly define the warmup as part of the benchmark. The CPU-per-second measurements require actual sampling intervals. |

## Races and platform-specific findings before the fixes

- **Possible missed wakeup in the remote-plugin fixture.** The queue-full branch reads the completion counter *after* submission returns. A completion that made space in between can be included in the baseline. If no further completion arrives, the fixture can wait five seconds and silently retry. Capture the generation before submitting, retain the stop predicate, and diagnose deadline expiry. [Fixture submission loop](../../tests/integration/plugins/playback-remote-plugin.cpp)
- **DirectSound paused drain versus stop.** The stop thread can finish before the test's loop executes once. Establish the overlap with a gate. The immediately preceding drain-cancellation case already demonstrates that approach. [DirectSound test](../../tests/integration/plugins/directsound-output.cpp)
- **Null Output cancellation.** Its start promise fires before buffer admission. The test explicitly allows stop-before-admission and checks ownership correctly in either outcome. A separate gate would be required to claim that this particular case always interrupts an already-blocked write. [Null Output test](../../tests/integration/plugins/null-output.cpp)
- **Windows ConPTY shutdown.** A 10 ms retry loop reissues cancellation while joining a thread blocked in synchronous input. This is a teardown race. Give that operation an overall failure deadline and verify the cancellation handoff. [ConPTY harness](../../tests/ui/support/windows-conpty.cpp)
- **Android fake-server reply queues.** Two album waits and one playback snapshot wait poll a blocking queue for non-emptiness before consuming the reply. On the instrumentation thread a single bounded queue take can both wait for delivery and claim the reply. One profile-save test repeatedly queries the DAO; a persistence completion or Room observation could drive that assertion. [Navigation tests](../../src/musikdroid/app/src/androidTest/java/io/casey/musikcube/remote/ComposeNavigationTest.kt) · [Playback queue test](../../src/musikdroid/app/src/androidTest/java/io/casey/musikcube/remote/PlaybackQueueScreenTest.kt)

## Sweep coverage and exceptions

Each reviewer independently covered the 270 tracked files under `tests/` (106 integration, 34 unit, 54 support, 29 UI, 44 scripts, three wiring/baseline files), all nine Android test sources, and repository CI and platform test orchestration. Both followed waits through fixture and runner helpers. They considered frame-count proxies, fixed sleeps, timed predicate loops, retry budgets, and tests that can pass before two operations actually overlap. The review covers first-party files present in the checkout. External bindings repositories and vendored submodule internals were excluded.

Both identified the PCM startup and HTTP handoff proxies, desktop integration polling, the indexer quiet window, and benchmark and service-runner delays. One also flagged the limits of the Null Output cancellation assertion and the DAO polling. The other identified the remote-plugin completion-counter ordering and DirectSound's potentially empty overlap loop. These findings describe possible interleavings, not experimentally reproduced failures.

Keep exact counts for tests comparing every frame of a known source, checking a fade across its defined duration, or validating sustained output after a transition. Keep virtual animation-clock advances that inspect specific intermediate UI states, CPU measurement intervals, real device pacing checks, and interruptible failure deadlines. Changing these to first-event assertions would remove coverage. A static review can identify a scheduling assumption; it cannot establish how often that interleaving occurs on hardware or CI.
