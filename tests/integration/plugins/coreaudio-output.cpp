#include <musikcore/runtime/Dispatcher.h>
#include <musikcore/common/Filesystem.h>
#include <musikcore/audio/Output.h>
#include <musikcore/musikcore.hpp>
#include "../../support/host-wakeup.h"
#include "../../support/plugins/OutputContract.h"
#include "../../support/plugins/OutputTiming.h"
#include "../../support/plugins/PluginCandidates.h"
#include <array>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>

using musik::core::audio::Output;
using musik::core::ffi::PluginRegistry;

/* silent, fixed storage exercises the actual output unit without accessing
user media or changing the system's selected/default audio device. */
struct Silence {
    std::array<float, 8192> samples {};
    musik::core::audio::Buffer block { samples.data(), static_cast<int>(samples.size()) };

    operator musik::core::audio::Buffer&() { return block; }
};

/* never compile assertions out of packaged-runtime validation. */
static void require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "CoreAudio output: %s\n", message);
        std::abort();
    }
}

/* only the test/player thread consumes completions; cancellation also returns
storage exactly once, while the hardware callback only publishes records. */
struct Sink final : Output::Writer::CompletionSink {
    void CompleteBuffer(musik::core::audio::Buffer*, mc_result result) override {
        require(result == MC_OK || result == MC_ERROR_CANCELLED, "meaningful completion outcome");
        ++count;
        successful += result == MC_OK;
    }
    unsigned count = 0;
    unsigned successful = 0;
};

/* collect the buffers returned by the device as the playback worker would. */
static void waitFor(Output::Writer& writer, Sink& sink, unsigned count) {
    while (sink.count < count) {
        writer.ProcessCompletions();
        if (sink.count < count) {
            writer.WaitForReturnedBuffer();
        }
    }
    require(sink.count == count, "each submitted buffer completes once");
}

/* write explicit little-endian WAV header fields; no user-owned media or
library is involved in the decoder-to-hardware integration case. */
static void littleEndian(std::ostream& output, uint32_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
        output.put(static_cast<char>((value >> (i * 8)) & 255));
    }
}

void reportCoreAudioTimeout(const musik::core::api::Player& player, const char* when);

/* capture the worker before asking for a snapshot, which may need a lock
held by the stalled thread. the isolated runner retains the report on failure. */
static void sampleThreads() {
    const auto pid = std::to_string(getpid());
    const auto* root = std::getenv("XDG_CONFIG_HOME");
    const auto path = std::string(root ? root : ".") + "/coreaudio-output.sample.txt";
    const auto child = fork();
    if (child == 0) {
        execl("/usr/bin/python3", "python3", CORE_AUDIO_SAMPLE_SCRIPT, pid.c_str(), path.c_str(),
            CORE_AUDIO_PLAYER_SOURCE, CORE_AUDIO_TEST_BINARY,
            static_cast<char*>(nullptr));
        _exit(127);
    }
    if (child < 0) {
        std::perror("fork sample");
        return;
    }
    int status;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            std::perror("waitpid sample");
            return;
        }
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        std::fprintf(stderr, "CoreAudio thread sample failed (wait status %d)\n", status);
    }
}

/* synchronous driver calls can block. watch each phase separately so a slow
device timing check cannot trigger a sample during a healthy player seek.
CTest still bounds the entire process. */
class HangWatchdog {
public:
    HangWatchdog() : worker([this] {
        std::unique_lock lock(this->mutex);
        if (!this->changed.wait_for(lock, std::chrono::seconds(24), [this] { return this->done; })) {
            std::fprintf(stderr, "CoreAudio test stalled; sampling all threads\n");
            sampleThreads();
            std::abort();
        }
    }) {}

    ~HangWatchdog() {
        {
            std::lock_guard lock(this->mutex);
            this->done = true;
        }
        this->changed.notify_one();
        this->worker.join();
    }

private:
    std::mutex mutex;
    std::condition_variable changed;
    bool done = false;
    std::thread worker;
};

/* exercise the public context/player API with a real decoder and C CoreAudio,
so host-only tests cannot hide a pipeline or service teardown integration bug. */
static void checkPublicPlayback(const std::string& directory) {
    HangWatchdog watchdog;
    const auto filename = musik::core::sdk::fs::pathFromUtf8(directory) / "silence.wav";
    constexpr unsigned rate = 48000;
    /* keep playback active beyond the CTest watchdog until the test seeks to
    the end. the sparse data chunk needs no large allocation or write. */
    constexpr unsigned fixtureSeconds = 60;
    {
        std::ofstream file(filename, std::ios::binary);
        const auto bytes = rate * fixtureSeconds * 2 * sizeof(float);
        file.write("RIFF", 4);
        littleEndian(file, bytes + 36, 4);
        file.write("WAVEfmt ", 8);
        littleEndian(file, 16, 4);
        littleEndian(file, 3, 2);
        littleEndian(file, 2, 2);
        littleEndian(file, rate, 4);
        littleEndian(file, rate * 8, 4);
        littleEndian(file, 8, 2);
        littleEndian(file, 32, 2);
        file.write("data", 4);
        littleEndian(file, bytes, 4);
        file.seekp(bytes - 1, std::ios::cur);
        file.put(0);
        require(bool(file), "silent WAV fixture written");
    }
    const std::unique_ptr<test_host_event, decltype(&test_host_event_destroy)> event(
        test_host_event_create(), test_host_event_destroy);
    require(bool(event), "public player wakeup event created");
    auto options = mc_context_options MC_CONTEXT_OPTIONS_DEFAULT;
    /* URI playback needs the decoder and output plugins. starting the library
    service also attempts to connect to a remote server in this fixture. */
    options.services = MC_SERVICE_PLUGINS;
    options.flags = MC_CONTEXT_ENABLE_LOGGING;
    options.plugin_directory = directory.c_str();
    options.wakeup = test_host_event_signal;
    options.wakeup_user_data = event.get();
    musik::core::api::Context context(options);
    const auto configuration = musik::core::api::ReadOutputConfiguration(context);
    require(configuration.selectedDriver == "CoreAudio" && !configuration.devices.empty(),
        "actual engine selects migrated CoreAudio");

    /* pin a device, then switch back to following macOS. callers need the
    empty ID to distinguish system default from a pin to today's default. */
    const auto& device = configuration.devices.front();
    require(musik::core::api::SelectOutputDevice(context, "CoreAudio", device.id) == MC_OK &&
            musik::core::api::ReadOutputConfiguration(context).selectedDevice.id == device.id,
        "configuration reports the pinned device");
    require(musik::core::api::SelectOutputDevice(context, "CoreAudio", {}) == MC_OK,
        "system default can replace a pin");
    const auto selected = musik::core::api::ReadOutputConfiguration(context).selectedDevice;
    require(selected.id.empty() && selected.name.empty(), "system default round trips as an empty selection");

    struct Observation {
        mc_player_snapshot snapshot = MC_PLAYER_SNAPSHOT_DEFAULT;
        unsigned callbacks = 0;
    } observed;

    musik::core::api::Player player(context);
    auto listener = player.RegisterListener([&observation = observed](const mc_player_event& notification) {
        const auto* snapshot = &notification.payload.snapshot;
        observation.snapshot = notification.payload.snapshot;
        ++observation.callbacks;
        std::fprintf(stderr, "CoreAudio callback #%u state=%u position=%.3fs duration=%.3fs\n",
            observation.callbacks, snapshot->state, snapshot->position, snapshot->duration);
    });

    const auto transition = [&](const char* operation, mc_player_state expected, auto command) {
        using namespace std::chrono;
        const unsigned previousCallbacks = observed.callbacks;
        unsigned wakes = 0;
        unsigned dispatches = 0;
        const auto started = steady_clock::now();
        std::fprintf(stderr, "CoreAudio %s begin: previous=%u expected=%u\n",
            operation, observed.snapshot.state, expected);
        const mc_result result = command();
        const auto accepted = steady_clock::now();
        std::fprintf(stderr, "CoreAudio %s command result=%d elapsed=%.2fms\n",
            operation, result, duration<double, std::milli>(accepted - started).count());
        require(result == MC_OK, operation);

        /* callbacks are delivered during dispatch and can coalesce. a callback
        from before the command cannot satisfy this transition. the host event
        latches signals arriving between dispatch and the condition wait. */
        const auto deadline = accepted + seconds(6);
        for (;;) {
            require(context.Dispatch() == MC_OK, "dispatch player notifications");
            ++dispatches;
            if (observed.callbacks != previousCallbacks && observed.snapshot.state == expected) {
                std::fprintf(stderr, "CoreAudio %s observed after %.2fms; wakes=%u dispatches=%u\n",
                    operation, duration<double, std::milli>(steady_clock::now() - accepted).count(),
                    wakes, dispatches);
                return;
            }
            const auto remaining = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (observed.snapshot.state == MC_PLAYER_FAILED || remaining <= 0 ||
                !test_host_event_wait_for(event.get(), static_cast<unsigned>(remaining)))
            {
                break;
            }
            ++wakes;
        }

        std::fprintf(stderr,
            "CoreAudio %s failed: expected=%u last callback=%u position=%.3fs callbacks=%u wakes=%u dispatches=%u\n",
            operation, expected, observed.snapshot.state, observed.snapshot.position,
            observed.callbacks - previousCallbacks, wakes, dispatches);
        reportCoreAudioTimeout(player, "before thread sample");
        sampleThreads();
        reportCoreAudioTimeout(player, "after thread sample");
        const auto current = player.Snapshot();
        std::fprintf(stderr, "CoreAudio post-sample snapshot state=%u position=%.3fs duration=%.3fs\n",
            current.state, current.position, current.duration);
        std::abort();
    };

    const auto path = filename.u8string();
    const std::string uri(path.begin(), path.end());
    transition("start", MC_PLAYER_PLAYING, [&] { return player.Play(uri); });
    transition("pause", MC_PLAYER_PAUSED, [&] { return player.Pause(); });
    transition("resume", MC_PLAYER_PLAYING, [&] { return player.Resume(); });
    transition("seek to final second, then finish", MC_PLAYER_FINISHED, [&] {
        return player.Seek(fixtureSeconds - 1);
    });
    transition("restart", MC_PLAYER_PLAYING, [&] { return player.Play(uri); });
    std::fprintf(stderr, "CoreAudio shutdown with live playback\n");
    require(context.Shutdown() == MC_OK, "public runtime stops live CoreAudio before unload");
    require(Output::InstanceCount() == 0, "runtime destroyed every native output before returning");
}

static bool checkNativeOutput(const PluginCandidates& candidates) {
    HangWatchdog watchdog;
    musik::core::runtime::Dispatcher mainDispatcher("test main");
    require(mainDispatcher.Bind() == MC_OK, "bind plugin dispatcher");
    PluginRegistry registry(mainDispatcher);
    require(registry.Initialize(candidates.Directory()) == MC_OK, "C CoreAudio plugin loads");
    const auto factory = registry.Find<mc_output_factory>("7277a19f-a5f7-4123-ac2d-c36273097b72");
    require(bool(factory), "C output factory registered");
    Output probe(factory, "coreaudio", "CoreAudio", "");
    const auto devices = probe.Devices();
    size_t available = 0;
    const auto enumerated = factory.Invoke([&](const mc_output_factory& api) {
        return api.visit_devices(
            api.context,
            [](void* state, const mc_output_device*) {
                ++*static_cast<size_t*>(state);
            },
            &available);
    });
    require(enumerated == MC_OK && available == devices.size(), "native enumeration succeeds before absence can skip");
    std::string nativeDefault;
    const auto defaultStatus = factory.Invoke([&](const mc_output_factory& api) {
        return api.read_default_device(
            api.context,
            [](void* state, const mc_output_device* device) {
                static_cast<std::string*>(state)->assign(device->id);
            },
            &nativeDefault);
    });
    require(defaultStatus == MC_OK || defaultStatus == MC_ERROR_NOT_FOUND,
        "default device query is not an operational failure");
    if (defaultStatus == MC_ERROR_NOT_FOUND) {
        std::puts("no physical output device available; native Audio Unit validation skipped");
        return false;
    }
    require(!nativeDefault.empty(), "default device metadata remains usable");

    mc_output_options sharedOptions = MC_OUTPUT_OPTIONS_DEFAULT;
    sharedOptions.format.sample_rate = 48000;
    sharedOptions.format.channels = 2;
    sharedOptions.queue_capacity_frames = 4096;
    require(factory.Invoke([&](const mc_output_factory& api) {
        std::fprintf(stderr, "CoreAudio native output contract on %s\n", nativeDefault.c_str());
        output_contract::Check(api, nullptr, sharedOptions);
        std::fprintf(stderr, "CoreAudio native timing contract\n");
        output_contract::CheckTiming(api, sharedOptions);
        return MC_OK;
    }) == MC_OK, "shared CoreAudio output contract");

    /* explicitly select the reported UID as well as using the default path.
    repeat construction/destruction with queued and paused audio. */
    for (unsigned run = 0; run < 3; ++run) {
        Output output(factory, "coreaudio", "CoreAudio", run == 1 ? nativeDefault : "");
        Silence silence;
        silence.block.SetSampleRate(output.GetDefaultSampleRate());
        require(silence.block.SampleRate() > 0, "device preferred format is available before prepare");
        Sink sink;
        Output::Writer writer(output, sink);
        std::fprintf(stderr, "CoreAudio native run=%u rate=%ld queue and drain\n", run, silence.block.SampleRate());
        require(output.Resume() == MC_OK, "resume native output");
        require(writer.TryQueueAudioBuffer(silence) == MC_OK, "hardware accepts silence");
        /* drain immediately after admission: empty device buffers must
        not be mistaken for completion while the output unit is still starting. */
        require(writer.Drain() == MC_OK, "immediate native drain succeeds");
        writer.ProcessCompletions();
        require(sink.count == 1 && sink.successful == 1, "immediate drain finishes accepted PCM without cancellation");
        require(
            writer.Drain() == MC_OK && writer.Drain() == MC_OK, "native drain waits for playback and repeats safely");
        require(writer.TryQueueAudioBuffer(silence) == MC_OK, "next same-format buffer");
        require(output.Pause() == MC_OK, "pause native output");
        output.Stop();
        waitFor(writer, sink, 2);

        /* stop closes admission until the host resumes and prepares a fresh
        device generation; a format change must also drain/reprepare safely. */
        require(output.Resume() == MC_OK, "resume stopped native output");
        silence.block.SetSampleRate(silence.block.SampleRate() == 44100 ? 48000 : 44100);
        require(writer.TryQueueAudioBuffer(silence) == MC_OK, "new generation accepts changed rate");
        waitFor(writer, sink, 3);
        output.Stop();
        output.Stop();
        writer.ProcessCompletions();
        require(sink.count == 3, "repeated stop creates no duplicate completion");
    }
    return true;
}

int main(int argc, char** argv) {
    require(argc == 3, "CoreAudio and decoder plugins supplied");
    PluginCandidates candidates(musik::core::sdk::fs::pathFromUtf8(argv[0]).parent_path() / "coreaudio-runs");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(argv[1]), "coreaudio");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(argv[2]), "decoder");
    if (!checkNativeOutput(candidates)) {
        return 77;
    }
    checkPublicPlayback(candidates.Directory());
}
