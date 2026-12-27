#include "../../support/plugins/TestHostDispatch.h"
#include <musikcore/plugin.h>
#include <musikcore/plugin/output.h>
#include <musikcore/plugin/services.h>
#include "../../support/plugins/OutputContract.h"
#include <windows.h>
#include "WasapiOutput.h"
#include "WasapiExclusiveFormat.h"
#include "windows-output-wait.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>
#include <thread>
#include <vector>

namespace {
    const mc_output_factory* factory = nullptr;
    const mc_configuration_api* configuration = nullptr;
    void require(bool condition, const char* message) {
        if (!condition) {
            std::fprintf(stderr, "WASAPI output: %s\n", message);
            std::abort();
        }
    }
    mc_result MC_CALL registerCapability(void*, const mc_plugin_capability* capability) {
        const std::string_view id(capability->id);
        if (id == MC_PLUGIN_CAPABILITY_OUTPUT) {
            factory = static_cast<const mc_output_factory*>(capability->api);
        }
        else if (id == MC_PLUGIN_CAPABILITY_CONFIGURATION) {
            configuration = static_cast<const mc_configuration_api*>(capability->api);
        }
        return MC_OK;
    }
    void MC_CALL logMessage(void*, mc_log_level, mc_string_view, mc_string_view) {}
    mc_result MC_CALL createError(void*, mc_result, mc_string_view, mc_error**) { return MC_ERROR_INTERNAL; }
    void MC_CALL destroyError(void*, mc_error**) {}
    struct Settings {
        bool resample = false;
        bool exclusive = false;
    };
    mc_result MC_CALL readBoolean(void* context, const char* key, bool fallback, bool* value) {
        const std::string_view name(key);
        const auto& settings = *static_cast<Settings*>(context);
        *value = name == "allow_decoder_resampling" ? settings.resample
            : name == "exclusive_mode" ? settings.exclusive
            : name == "enable_audio_endpoint_routing" ? true
            : fallback;
        return MC_OK;
    }
    struct Completions {
        std::atomic<unsigned> count { 0 };
        std::atomic<unsigned> readyCount { 0 };
        std::atomic<mc_result> result { MC_ERROR_INTERNAL };
    };
    void MC_CALL completed(void* context, uint64_t token, mc_result result) {
        auto& completion = *static_cast<Completions*>(context);
        require(token == 1, "token is preserved");
        completion.result.store(result);
        ++completion.count;
    }
    void MC_CALL ready(void* context) { ++static_cast<Completions*>(context)->readyCount; }

    void checkExclusivePcm() {
        WAVEFORMATEXTENSIBLE format {};
        format.Format.wFormatTag = WAVE_FORMAT_PCM;
        format.Format.wBitsPerSample = 16;
        format.Samples.wValidBitsPerSample = 16;
        const float pcm[] { -2.0f, -1.0f, 1.0f, 2.0f, std::numeric_limits<float>::quiet_NaN() };
        BYTE output[sizeof(pcm)] {};
        wasapi::WriteExclusivePcm(format, pcm, 5, 0.5f, output);
        const BYTE expected16[] { 0, 0x80, 0, 0xc0, 0, 0x40, 0xff, 0x7f, 0, 0 };
        require(std::memcmp(output, expected16, sizeof(expected16)) == 0,
            "16-bit conversion applies gain, saturates, and handles NaN");

        format.Format.wBitsPerSample = 24;
        format.Samples.wValidBitsPerSample = 24;
        wasapi::WriteExclusivePcm(format, pcm + 1, 2, 1.0f, output);
        const BYTE expected24[] { 0, 0, 0x80, 0xff, 0xff, 0x7f };
        require(std::memcmp(output, expected24, sizeof(expected24)) == 0, "packed 24-bit PCM byte order");

        format.Format.wBitsPerSample = 32;
        wasapi::WriteExclusivePcm(format, pcm + 1, 2, 1.0f, output);
        const BYTE expected32[] { 0, 0, 0, 0x80, 0, 0xff, 0xff, 0x7f };
        require(std::memcmp(output, expected32, sizeof(expected32)) == 0, "24 valid bits are left-aligned");

        format.Format.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        float floats[2] {};
        wasapi::WriteExclusivePcm(format, pcm + 1, 2, 0.5f, reinterpret_cast<BYTE*>(floats));
        require(floats[0] == -0.5f && floats[1] == 0.5f, "float output applies software gain");
        require(wasapi::ExclusiveResult(AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED) == MC_ERROR_PLUGIN &&
            wasapi::ExclusiveResult(AUDCLNT_E_DEVICE_IN_USE) == MC_ERROR_BUSY &&
            wasapi::ExclusiveResult(AUDCLNT_E_UNSUPPORTED_FORMAT) == MC_ERROR_UNSUPPORTED,
            "exclusive access failures have distinct SDK results");
    }
}

int main(int argc, char** argv) {
    require(argc == 2, "plugin path supplied");
    checkExclusivePcm();
    const auto library = LoadLibraryA(argv[1]);
    require(library != nullptr, "load plugin");
    const auto entry = reinterpret_cast<mc_plugin_get_api_fn>(GetProcAddress(library, "mc_plugin_get_api"));
    require(entry != nullptr, "C entry point exists");
    mc_plugin_host host = MC_PLUGIN_HOST_DEFAULT;
    host.dispatch = &testHostDispatch;
    host.log = logMessage;
    host.create_error = createError;
    host.destroy_error = destroyError;
    host.register_plugin_capability = registerCapability;
    mc_plugin_api plugin = MC_PLUGIN_API_DEFAULT;
    require(entry(MC_PLUGIN_ABI_VERSION, &host, &plugin, nullptr) == MC_OK, "negotiate plugin");
    void* pluginState = nullptr;
    require(plugin.initialize(&host, &pluginState, nullptr) == MC_OK && factory && configuration,
        "register output and configuration");
    require(configuration->boolean_count == 3 && configuration->number_count == 0,
        "event-driven output has no device buffer-length setting");
    bool foundExclusive = false;
    for (size_t i = 0; i < configuration->boolean_count; ++i) {
        const auto& setting = configuration->booleans[i];
        if (std::string_view(setting.key) == "exclusive_mode") {
            foundExclusive = !setting.default_value;
        }
    }
    require(foundExclusive, "exclusive mode is registered and defaults off");
    Settings values;
    mc_plugin_settings_service settings = MC_PLUGIN_SETTINGS_SERVICE_DEFAULT;
    settings.context = &values;
    settings.read_boolean = readBoolean;
    mc_plugin_services services = MC_PLUGIN_SERVICES_DEFAULT;
    services.instance_dispatch = &testHostDispatch;
    services.settings = &settings;
    void* instance = nullptr;
    require(factory->create(factory->context, &services, &instance, nullptr) == MC_OK && instance,
        "create unopened instance");
    const auto* api = factory->instance_api;
    mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
    require(api->get_default_format(instance, {}, &format) == MC_ERROR_UNSUPPORTED,
        "disabled decoder resampling leaves the decoder rate unchanged");
    values.resample = true;
    const auto formatResult = api->get_default_format(instance, {}, &format);
    require(formatResult == MC_OK || formatResult == MC_ERROR_NOT_FOUND, "query the default endpoint");
    if (formatResult == MC_OK) {
        require(format.sample_rate && format.channels, "mix format contains rate and channels");
        Completions completion;
        mc_output_callbacks callbacks = MC_OUTPUT_CALLBACKS_DEFAULT;
        callbacks.context = &completion;
        callbacks.completed = completed;
        callbacks.ready = ready;
        mc_output_options options = MC_OUTPUT_OPTIONS_DEFAULT;
        options.format = format;
        options.queue_capacity_frames = 128;
        output_contract::Check(*factory, &services, options);
        require(api->prepare(instance, &options, &callbacks, nullptr) == MC_OK, "prepare shared endpoint");
        mc_output_timing idle = MC_OUTPUT_TIMING_DEFAULT;
        require(api->get_timing(instance, &idle) == MC_OK &&
            (!(idle.valid_flags & MC_OUTPUT_TIMING_PLAYED) || idle.frames_played_by_driver == 0),
            "idle stream time is not reported as played PCM");
        std::vector<float> silence(256 * format.channels);
        mc_output_buffer buffer = MC_OUTPUT_BUFFER_DEFAULT;
        buffer.token = 1;
        buffer.pcm = {
            .data = silence.data(),
            .frame_count = 256,
            .format = format,
        };
        require(api->queue_audio_buffer(instance, &buffer) == MC_OK && completion.count.load() == 1 &&
            completion.result.load() == MC_OK, "return the accepted buffer exactly once");
        require(api->pause(instance) == MC_OK && api->resume(instance) == MC_OK, "pause and resume");
        require(api->drain(instance, nullptr) == MC_OK, "drain device padding");
        require(api->pause(instance) == MC_OK, "pause before queueing");
        buffer.pcm.frame_count = 256;
        require(api->queue_audio_buffer(instance, &buffer) == MC_ERROR_BUFFER_TOO_SMALL,
            "paused block exceeding capacity can never fit");
        completion.count.store(0);
        buffer.pcm.frame_count = 128;
        require(api->queue_audio_buffer(instance, &buffer) == MC_OK && completion.count.load() == 1,
            "paused device accepts PCM when it has space");
        buffer.pcm.frame_count = 1;
        require(api->queue_audio_buffer(instance, &buffer) == MC_ERROR_QUEUE_FULL,
            "paused full queue rejects a block that otherwise fits");
        require(api->drain(instance, nullptr) == MC_ERROR_IN_FLIGHT, "paused drain reports pending PCM");
        const auto readyBeforeResume = completion.readyCount.load();
        require(api->resume(instance) == MC_OK && api->drain(instance, nullptr) == MC_OK,
            "resumed device drains the paused PCM");
        require(completion.readyCount.load() > readyBeforeResume, "resume wakes a rejected producer");
        completion.count.store(0);
        const size_t pacedFrames = format.sample_rate / 4;
        std::vector<float> pacedSilence(pacedFrames * format.channels);
        buffer.pcm = {
            .data = pacedSilence.data(),
            .frame_count = pacedFrames,
            .format = format,
        };
        require(api->queue_audio_buffer(instance, &buffer) == MC_OK && completion.count.load() == 1 &&
            completion.result.load() == MC_OK, "device events make progress on a paced write");
        require(api->drain(instance, nullptr) == MC_OK, "drain the paced write");
        completion.count.store(0);
        buffer.pcm.frame_count = 128;
        require(api->queue_audio_buffer(instance, &buffer) == MC_OK, "submit final short block");
        mc_output_timing beforeIdle = MC_OUTPUT_TIMING_DEFAULT;
        require(api->get_timing(instance, &beforeIdle) == MC_OK, "read timing after short block");
        require(api->drain(instance, nullptr) == MC_OK, "final short block drained");
        mc_output_timing afterIdle = MC_OUTPUT_TIMING_DEFAULT;
        require(api->get_timing(instance, &afterIdle) == MC_OK, "read timing after playback becomes idle");
        if (beforeIdle.valid_flags & MC_OUTPUT_TIMING_PLAYED) {
            require(afterIdle.frames_played_by_driver == 256 + 128 + pacedFrames + 128 &&
                (afterIdle.valid_flags & MC_OUTPUT_TIMING_ESTIMATED),
                "timing advances to submitted frames without counting idle time");
        }
        mc_output_timing timing = MC_OUTPUT_TIMING_DEFAULT;
        require(api->get_timing(instance, &timing) == MC_OK, "read nonblocking timing snapshot");
        if (timing.valid_flags & MC_OUTPUT_TIMING_PLAYED) {
            require(timing.generation && timing.frames_played_timestamp_ns, "device clock has a generation and timestamp");
        }
        const auto generation = timing.generation;
        require(api->pause(instance) == MC_OK, "pause before replacing a track");
        require(api->flush && api->flush(instance) == MC_OK, "flush the prepared endpoint");
        require(api->queue_audio_buffer(instance, &buffer) == MC_OK, "submit replacement without preparing again");
        require(api->drain(instance, nullptr) == MC_OK, "drain replacement PCM");
        require(api->stop(instance) == MC_OK, "stop the first device generation");
        timing = MC_OUTPUT_TIMING_DEFAULT;
        require(api->get_timing(instance, &timing) == MC_OK && timing.valid_flags == 0,
            "stopped output does not report a stale device clock");
        require(api->prepare(instance, &options, &callbacks, nullptr) == MC_OK, "prepare after stop");
        timing = MC_OUTPUT_TIMING_DEFAULT;
        require(api->get_timing(instance, &timing) == MC_OK, "query the new device generation");
        if (generation && (timing.valid_flags & MC_OUTPUT_TIMING_PLAYED)) {
            require(timing.generation != generation, "reprepare changes the timing generation");
        }

        require(api->stop(instance) == MC_OK, "release endpoint before interrupted write");
        WasapiOutput native(&services);
        require(native.Prepare(options, callbacks) == MC_OK, "prepare for interrupted write");
        completion.count.store(0);
        const size_t longFrames = static_cast<size_t>(format.sample_rate) * 8;
        std::vector<float> longSilence(longFrames * format.channels);
        buffer.pcm = {
            .data = longSilence.data(),
            .frame_count = longFrames,
            .format = format,
        };
        mc_result writeResult = MC_ERROR_INTERNAL;
        output_wait_test::armed = true;
        std::thread writer([&] { writeResult = native.QueueAudioBuffer(buffer); });
        require(output_wait_test::entered.try_acquire_for(std::chrono::seconds(5)),
            "partial write reached the device-capacity wait");
        mc_output_timing concurrent = MC_OUTPUT_TIMING_DEFAULT;
        require(native.GetTiming(concurrent) == MC_OK &&
            (concurrent.valid_flags & MC_OUTPUT_TIMING_PLAYED) && concurrent.frames_played_timestamp_ns,
            "timing remains readable while the writer is waiting");
        require(native.Stop() == MC_OK, "stop interrupts a paced write");
        writer.join();
        require(writeResult == MC_OK && completion.count.load() == 1 &&
            completion.result.load() == MC_ERROR_CANCELLED,
            "partially accepted PCM returns once as cancelled");

        values.exclusive = true;
        auto invalid = options;
        invalid.format.sample_rate = UINT32_MAX;
        require(api->prepare(instance, &invalid, &callbacks, nullptr) == MC_ERROR_UNSUPPORTED,
            "exclusive output reports an unsupported source format");
        values.resample = false;
        mc_audio_format exclusiveFormat = MC_AUDIO_FORMAT_DEFAULT;
        require(api->get_default_format(instance, {}, &exclusiveFormat) == MC_ERROR_UNSUPPORTED,
            "exclusive mode also leaves the decoder rate unchanged when resampling is off");
        values.resample = true;
        const auto probe = api->get_default_format(instance, {}, &exclusiveFormat);
        const auto unavailable = [](mc_result result) {
            return result == MC_ERROR_BUSY || result == MC_ERROR_PLUGIN || result == MC_ERROR_UNSUPPORTED;
        };
        require(probe == MC_OK || unavailable(probe), "probe supported exclusive endpoint formats");
        if (probe == MC_OK) {
            options.format = exclusiveFormat;
            options.queue_capacity_frames = 0;
            options.initial_volume = 0.5;
            const auto prepare = api->prepare(instance, &options, &callbacks, nullptr);
            require(prepare == MC_OK || unavailable(prepare), "open exclusive endpoint or report its restriction");
            if (prepare == MC_OK) {
                require(native.Prepare(options, callbacks) == MC_ERROR_BUSY,
                    "a second exclusive stream reports that the endpoint is busy");
                require(api->pause(instance) == MC_OK, "pause exclusive stream");
                completion.count = 0;
                std::vector<float> sample(exclusiveFormat.channels);
                buffer.pcm = {
                    .data = sample.data(),
                    .frame_count = 1,
                    .format = exclusiveFormat,
                };
                require(api->queue_audio_buffer(instance, &buffer) == MC_OK && completion.count == 1,
                    "stage a partial exclusive packet while paused");
                require(api->drain(instance, nullptr) == MC_ERROR_IN_FLIGHT,
                    "paused drain preserves staged exclusive audio");
                require(api->resume(instance) == MC_OK && api->drain(instance, nullptr) == MC_OK,
                    "resume and drain a zero-padded exclusive packet");
                timing = MC_OUTPUT_TIMING_DEFAULT;
                require(api->get_timing(instance, &timing) == MC_OK && timing.frames_played_by_driver == 1,
                    "exclusive timing counts real frames without padding");

                const auto frames = exclusiveFormat.sample_rate / 4;
                std::vector<float> block(static_cast<size_t>(frames) * exclusiveFormat.channels);
                buffer.pcm = {
                    .data = block.data(),
                    .frame_count = frames,
                    .format = exclusiveFormat,
                };
                require(api->queue_audio_buffer(instance, &buffer) == MC_OK &&
                    api->drain(instance, nullptr) == MC_OK && completion.count == 2,
                    "exclusive device events pace a multi-packet write");
                timing = MC_OUTPUT_TIMING_DEFAULT;
                require(api->get_timing(instance, &timing) == MC_OK && timing.frames_played_by_driver == frames + 1,
                    "exclusive timing advances across full and partial packets");
                require(api->flush(instance) == MC_OK, "flush and reprime exclusive stream");
                require(api->stop(instance) == MC_OK, "release exclusive endpoint for cancellation test");
                require(native.Prepare(options, callbacks) == MC_OK, "prepare exclusive stream for interrupted write");
                completion.count = 0;
                const auto interruptedFrames = static_cast<size_t>(exclusiveFormat.sample_rate) * 8;
                std::vector<float> interrupted(interruptedFrames * exclusiveFormat.channels);
                buffer.pcm = {
                    .data = interrupted.data(),
                    .frame_count = interruptedFrames,
                    .format = exclusiveFormat,
                };
                output_wait_test::armed = true;
                std::thread exclusiveWriter([&] { writeResult = native.QueueAudioBuffer(buffer); });
                require(output_wait_test::entered.try_acquire_for(std::chrono::seconds(5)),
                    "exclusive write reached its device-capacity wait");
                require(native.Stop() == MC_OK, "stop wakes an exclusive device wait");
                exclusiveWriter.join();
                require(writeResult == MC_OK && completion.count == 1 && completion.result == MC_ERROR_CANCELLED,
                    "interrupted exclusive write completes its accepted token once");
                if (exclusiveFormat.channels == 2) {
                    auto mono = options;
                    mono.format.channels = 1;
                    mono.format.channel_layout = 0;
                    require(api->prepare(instance, &mono, &callbacks, nullptr) == MC_OK,
                        "exclusive mono source plays on a stereo-capable endpoint");
                    completion.count = 0;
                    const float monoPcm[] { 0.125f, -0.125f };
                    buffer.pcm = {
                        .data = monoPcm,
                        .frame_count = 2,
                        .format = mono.format,
                    };
                    require(api->queue_audio_buffer(instance, &buffer) == MC_OK &&
                        api->drain(instance, nullptr) == MC_OK && completion.count == 1,
                        "exclusive mono write drains at the source frame count");
                    timing = MC_OUTPUT_TIMING_DEFAULT;
                    require(api->get_timing(instance, &timing) == MC_OK && timing.frames_played_by_driver == 2,
                        "exclusive timing counts mono source frames");
                }
                std::puts("Exclusive WASAPI playback checks passed.");
            }
            else {
                std::printf("Exclusive WASAPI playback skipped after prepare returned %d.\n", prepare);
            }
        }
        else {
            std::printf("Exclusive WASAPI playback skipped after format probing returned %d.\n", probe);
        }
    }
    else {
        std::puts("No default WASAPI endpoint; playback checks skipped.");
    }
    require(api->stop(instance) == MC_OK, "stop before destroy");
    api->destroy(instance);
    plugin.shutdown(pluginState);
    require(FreeLibrary(library) != 0, "unload plugin");
    return formatResult == MC_ERROR_NOT_FOUND ? 77 : 0;
}
