#include <musikcore/common/Filesystem.h>
#include <musikcore/audio/Output.h>
#include <musikcore/musikcore.hpp>
#include "../../support/host-wakeup.h"
#include "../../support/plugins/OutputContract.h"
#include "../../support/plugins/OutputTiming.h"
#include <fstream>
#include <chrono>
#include "../../support/plugins/PluginCandidates.h"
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
catalog is involved in the decoder-to-hardware integration case. */
static void littleEndian(std::ostream& output, uint32_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
        output.put(static_cast<char>((value >> (i * 8)) & 255));
    }
}

/* capture the worker before asking for a snapshot, which may need a lock
held by the stalled thread. the isolated runner retains the report on failure. */
static void sampleThreads() {
    const auto pid = std::to_string(getpid());
    const auto* root = std::getenv("XDG_CONFIG_HOME");
    const auto path = std::string(root ? root : ".") + "/coreaudio-output.sample.txt";
    const auto child = fork();
    if (child == 0) {
        execl("/usr/bin/sample", "sample", pid.c_str(), "1", "10", "-file", path.c_str(),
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

/* exercise the public context/player API with a real decoder and C CoreAudio,
so host-only tests cannot hide a pipeline or service teardown integration bug. */
static void checkPublicPlayback(const std::string& directory) {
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
    options.plugin_directory = { directory.data(), directory.size() };
    options.wakeup = test_host_event_signal;
    options.wakeup_user_data = event.get();
    musik::core::api::Context context(options);
    const auto configuration = musik::core::api::ReadOutputConfiguration();
    require(configuration.selectedDriver == "CoreAudio" && !configuration.devices.empty(),
        "actual engine selects migrated CoreAudio");

    /* pin a device, then switch back to following macOS. callers need the
    empty ID to distinguish system default from a pin to today's default. */
    const auto& device = configuration.devices.front();
    require(musik::core::api::SelectOutputDevice("CoreAudio", device.id) == MC_OK &&
            musik::core::api::ReadOutputConfiguration().selectedDevice.id == device.id,
        "configuration reports the pinned device");
    require(musik::core::api::SelectOutputDevice("CoreAudio", {}) == MC_OK,
        "system default can replace a pin");
    const auto selected = musik::core::api::ReadOutputConfiguration().selectedDevice;
    require(selected.id.empty() && selected.name.empty(), "system default round trips as an empty selection");

    mc_player_snapshot observed = MC_PLAYER_SNAPSHOT_DEFAULT;
    musik::core::api::Player player(context);
    require(player.SetCallback([](void* data, const mc_player_snapshot* snapshot) {
        *static_cast<mc_player_snapshot*>(data) = *snapshot;
        std::fprintf(stderr, "CoreAudio player state=%u position=%.3fs duration=%.3fs\n",
            snapshot->state, snapshot->position, snapshot->duration);
    }, &observed) == MC_OK, "subscribe to public player state");

    const auto await = [&](mc_player_state expected, const char* operation) {
        using namespace std::chrono;
        const auto deadline = steady_clock::now() + std::chrono::seconds(6);
        std::fprintf(stderr, "CoreAudio %s: awaiting state %u\n", operation, expected);
        while (observed.state != expected) {
            require(context.Dispatch() == MC_OK, "native player dispatch");
            if (observed.state == expected) {
                return;
            }
            const auto remaining = ceil<milliseconds>(deadline - steady_clock::now()).count();
            if (observed.state == MC_PLAYER_FAILED || remaining <= 0 ||
                !test_host_event_wait_for(event.get(), static_cast<unsigned>(remaining)))
            {
                std::fprintf(stderr, "CoreAudio %s: expected state %u, observed %u\n",
                    operation, expected, observed.state);
                if (observed.state != MC_PLAYER_FAILED) {
                    sampleThreads();
                    const auto current = player.Snapshot();
                    std::fprintf(stderr, "CoreAudio current state=%u position=%.3fs; last callback state=%u position=%.3fs\n",
                        current.state, current.position, observed.state, observed.position);
                }
                std::abort();
            }
        }
    };
    const auto path = filename.u8string();
    const std::string uri(path.begin(), path.end());
    require(player.Play(uri) == MC_OK, "public URI playback admitted");
    await(MC_PLAYER_PLAYING, "start");
    require(player.Pause() == MC_OK, "public CoreAudio pause");
    await(MC_PLAYER_PAUSED, "pause");
    require(player.Resume() == MC_OK, "public CoreAudio resume");
    await(MC_PLAYER_PLAYING, "resume");
    require(player.Seek(fixtureSeconds - 1) == MC_OK, "seek near end of native playback");
    await(MC_PLAYER_FINISHED, "finish after seek");
    require(player.Play(uri) == MC_OK, "native playback restarts");
    await(MC_PLAYER_PLAYING, "restart");
    require(context.Shutdown() == MC_OK, "public runtime stops live CoreAudio before unload");
    require(Output::InstanceCount() == 0, "runtime destroyed every native output before returning");
}

int main(int argc, char** argv) {
    require(argc == 3, "CoreAudio and decoder plugins supplied");
    PluginCandidates candidates(musik::core::sdk::fs::pathFromUtf8(argv[0]).parent_path() / "coreaudio-runs");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(argv[1]), "coreaudio");
    candidates.Add(musik::core::sdk::fs::pathFromUtf8(argv[2]), "decoder");
    PluginRegistry registry;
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
                static_cast<std::string*>(state)->assign(device->id.data, device->id.length);
            },
            &nativeDefault);
    });
    require(defaultStatus == MC_OK || defaultStatus == MC_ERROR_NOT_FOUND,
        "default device query is not an operational failure");
    if (defaultStatus == MC_ERROR_NOT_FOUND) {
        std::puts("no physical output device available; native Audio Unit validation skipped");
        return 77;
    }
    require(!nativeDefault.empty(), "default device metadata remains usable");

    mc_output_options sharedOptions = MC_OUTPUT_OPTIONS_DEFAULT;
    sharedOptions.format.sample_rate = 48000;
    sharedOptions.format.channels = 2;
    sharedOptions.queue_capacity_frames = 4096;
    require(factory.Invoke([&](const mc_output_factory& api) {
        output_contract::Check(api, nullptr, sharedOptions);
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
        output.Resume();
        require(writer.TryQueueAudioBuffer(silence) == MC_OK, "hardware accepts silence");
        /* drain immediately after admission: empty device buffers must
        not be mistaken for completion while the output unit is still starting. */
        require(writer.Drain() == MC_OK, "immediate native drain succeeds");
        writer.ProcessCompletions();
        require(sink.count == 1 && sink.successful == 1, "immediate drain finishes accepted PCM without cancellation");
        require(
            writer.Drain() == MC_OK && writer.Drain() == MC_OK, "native drain waits for playback and repeats safely");
        require(writer.TryQueueAudioBuffer(silence) == MC_OK, "next same-format buffer");
        output.Pause();
        output.Stop();
        waitFor(writer, sink, 2);

        /* stop closes admission until the host resumes and prepares a fresh
        device generation; a format change must also drain/reprepare safely. */
        output.Resume();
        silence.block.SetSampleRate(silence.block.SampleRate() == 44100 ? 48000 : 44100);
        require(writer.TryQueueAudioBuffer(silence) == MC_OK, "new generation accepts changed rate");
        waitFor(writer, sink, 3);
        output.Stop();
        output.Stop();
        writer.ProcessCompletions();
        require(sink.count == 3, "repeated stop creates no duplicate completion");
    }
    checkPublicPlayback(candidates.Directory());
}
