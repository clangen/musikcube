#include <plugins/coreaudioout/CoreAudioOut.h>
#include "../../support/plugins/OutputContract.h"

#include <CoreAudio/CoreAudio.h>
#include <CoreAudio/HostTime.h>
#include <array>
#include <string>

using output_contract::Require;

namespace {
    /* stand in for the device and capture the callback registered by `Prepare()`.
    the test chooses exactly how many frames the device requests at each step. */
    AURenderCallbackStruct render {};
    int component;
    int unit;
    unsigned starts = 0;
    unsigned stops = 0;
    unsigned resets = 0;
    uint64_t now = 1'000'000'000;

    uint64_t clockNanos() noexcept {
        return now;
    }

    template<size_t Samples>
    void checkRender(const std::array<float, Samples>& expected, uint64_t lead = 0) {
        static_assert(Samples % 2 == 0);
        std::array<float, Samples> actual;
        actual.fill(99.0f);
        AudioBufferList buffers {};
        buffers.mNumberBuffers = 1;
        buffers.mBuffers[0] = {
            .mNumberChannels = 2,
            .mDataByteSize = sizeof(actual),
            .mData = actual.data(),
        };
        AudioUnitRenderActionFlags flags = 0;
        AudioTimeStamp timestamp {};
        if (lead) {
            timestamp.mFlags = kAudioTimeStampHostTimeValid;
            timestamp.mHostTime = AudioGetCurrentHostTime() + AudioConvertNanosToHostTime(lead);
        }
        Require(render.inputProc(render.inputProcRefCon, &flags, &timestamp, 0, Samples / 2, &buffers) == noErr,
            "render callback succeeds");
        Require(actual == expected, "rendered stereo samples have the expected order, gain, and silence");
    }
}

extern "C" {
    UInt64 AudioGetCurrentHostTime() {
        return AudioConvertNanosToHostTime(now);
    }

    OSStatus AudioObjectGetPropertyData(AudioObjectID, const AudioObjectPropertyAddress* address,
        UInt32, const void*, UInt32*, void* data)
    {
        Require(address->mSelector == kAudioHardwarePropertyDefaultOutputDevice, "query default output device");
        *static_cast<AudioDeviceID*>(data) = 1;
        return noErr;
    }

    AudioComponent AudioComponentFindNext(AudioComponent, const AudioComponentDescription*) {
        return reinterpret_cast<AudioComponent>(&component);
    }

    OSStatus AudioComponentInstanceNew(AudioComponent, AudioComponentInstance* instance) {
        *instance = reinterpret_cast<AudioComponentInstance>(&unit);
        return noErr;
    }

    OSStatus AudioUnitSetProperty(AudioUnit, AudioUnitPropertyID property, AudioUnitScope, AudioUnitElement,
        const void* data, UInt32)
    {
        if (property == kAudioUnitProperty_SetRenderCallback) {
            render = *static_cast<const AURenderCallbackStruct*>(data);
        }
        return noErr;
    }

    OSStatus AudioUnitInitialize(AudioUnit) { return noErr; }
    OSStatus AudioOutputUnitStart(AudioUnit) {
        ++starts;
        return noErr;
    }
    OSStatus AudioOutputUnitStop(AudioUnit) {
        ++stops;
        return noErr;
    }
    OSStatus AudioUnitReset(AudioUnit, AudioUnitScope, AudioUnitElement) {
        ++resets;
        return noErr;
    }
    OSStatus AudioComponentInstanceDispose(AudioComponentInstance) { return noErr; }
}

int main() {
    std::string report;
    auto host = mc_plugin_host MC_PLUGIN_HOST_DEFAULT;
    host.host_context = &report;
    host.log = [](void* context, mc_log_level, mc_string_view, mc_string_view message) {
        static_cast<std::string*>(context)->assign(message.data, message.length);
    };
    auto services = mc_plugin_services MC_PLUGIN_SERVICES_DEFAULT;
    services.host = &host;
    CoreAudioOut output(&services, clockNanos);
    unsigned wakeups = 0;
    auto callbacks = mc_output_callbacks MC_OUTPUT_CALLBACKS_DEFAULT;
    callbacks.context = &wakeups;
    callbacks.ready = [](void* context) { ++*static_cast<unsigned*>(context); };
    callbacks.completed = [](void*, uint64_t, mc_result) {};
    auto options = mc_output_options MC_OUTPUT_OPTIONS_DEFAULT;
    options.format.sample_rate = 48000;
    options.format.channels = 2;
    options.queue_capacity_frames = 4;
    options.initial_volume = 1.0;
    Require(output.Prepare(options, callbacks) == MC_OK && render.inputProc, "register render callback");

    auto queue = [&](uint64_t token, const auto& samples) {
        auto block = mc_output_buffer MC_OUTPUT_BUFFER_DEFAULT;
        block.token = token;
        block.pcm.format = options.format;
        block.pcm.data = samples.data();
        block.pcm.frame_count = samples.size() / 2;
        return output.QueueAudioBuffer(block);
    };

    /* leave one frame near the end, then wrap the next write across the ring boundary. */
    const std::array first { 0.125f, -0.125f, 0.25f, -0.25f, 0.5f, -0.5f };
    Require(queue(1, first) == MC_OK, "queue first three frames");
    checkRender(std::array { 0.125f, -0.125f, 0.25f, -0.25f });
    const std::array second { 0.75f, -0.75f, 1.0f, -1.0f, -0.5f, 0.5f };
    Require(queue(2, second) == MC_OK, "wrap write and fill the ring");

    const std::array pending { -0.25f, 0.25f, -0.75f, 0.75f };
    Require(queue(3, pending) == MC_ERROR_QUEUE_FULL, "two-frame write must wait");
    Require(output.SetVolume(0.5) == MC_OK, "apply gain to already queued frames");
    checkRender(std::array { 0.25f, -0.25f });
    Require(wakeups == 0, "one free frame cannot admit the pending write");
    checkRender(std::array { 0.375f, -0.375f });
    Require(wakeups == 1, "wake as soon as two frames fit");
    Require(queue(3, pending) == MC_OK, "accept the original write on retry");

    /* advance one frame, wrap a write, then wrap a single read and underrun. */
    checkRender(std::array { 0.5f, -0.5f });
    const std::array last { 0.125f, -0.125f };
    Require(queue(4, last) == MC_OK, "queue final frame");
    checkRender(std::array { -0.25f, 0.25f, -0.125f, 0.125f, -0.375f, 0.375f, 0.0625f, -0.0625f, 0.0f, 0.0f });
    Require(wakeups == 1, "rendering additional frames does not repeat the wakeup");
    Require(queue(5, first) == MC_OK && queue(6, pending) == MC_ERROR_QUEUE_FULL, "block a write before seek");
    auto timing = mc_output_timing MC_OUTPUT_TIMING_DEFAULT;
    Require(output.GetTiming(timing) == MC_OK, "read timing before seek");
    const auto generation = timing.generation;
    Require(output.Flush() == MC_OK && starts == 1 && !stops && !resets, "seek keeps the Audio Unit running");
    Require(wakeups == 2, "seek makes room for the rejected write");
    Require(output.GetTiming(timing) == MC_OK && timing.generation != generation &&
            timing.frames_played_by_driver == 0 && timing.queued_seconds == 0,
        "seek resets the audible timeline");
    Require(queue(6, pending) == MC_OK, "accept the next block after seek");
    checkRender(std::array { -0.125f, 0.125f, -0.375f, 0.375f, 0.0f, 0.0f });
    Require(output.Pause() == MC_OK && queue(7, first) == MC_OK, "queue while paused");
    Require(report.empty(), "trailing silence before a seek is not an underrun");
    Require(output.Flush() == MC_OK && queue(8, last) == MC_OK, "seek resumes paused playback");
    checkRender(std::array { 0.0625f, -0.0625f, 0.0f, 0.0f });

    Require(output.Flush() == MC_OK && queue(9, last) == MC_OK, "start a fresh clock");
    checkRender(std::array { 0.0625f, -0.0625f }, 200'000'000);
    now += 100'000'000;
    Require(output.GetTiming(timing) == MC_OK && timing.frames_played_by_driver == 0,
        "preserve a valid high-latency device timestamp");
    now += 101'000'000;
    Require(output.GetTiming(timing) == MC_OK && timing.frames_played_by_driver == 1,
        "the first frame becomes audible on the device clock");
    Require(queue(10, last) == MC_OK, "queue before a device clock discontinuity");
    checkRender(std::array { 0.0625f, -0.0625f }, 18'500'000'000);
    now += 1'000'000;
    Require(output.GetTiming(timing) == MC_OK && timing.frames_played_by_driver == 2 &&
            timing.queued_seconds == 0,
        "a faulty host timestamp cannot strand a rendered frame for 18 seconds");
    Require(output.Drain() == MC_OK, "drain follows the corrected audible clock");
    Require(output.Pause() == MC_OK && report.find("1 implausible timestamps") != std::string::npos,
        "report the rejected timestamp outside the render callback");
    report.clear();
    Require(output.Flush() == MC_OK, "restart after clock check");
    checkRender(std::array { 0.0f, 0.0f });
    Require(queue(11, last) == MC_OK, "supply a partial buffer");
    checkRender(std::array { 0.0625f, -0.0625f, 0.0f, 0.0f });
    checkRender(std::array { 0.0f, 0.0f, 0.0f, 0.0f });
    Require(queue(12, last) == MC_OK, "resume after starvation");
    now += 50'000'000;
    checkRender(std::array { 0.0625f, -0.0625f, 0.0f, 0.0f });
    Require(report.empty(), "rendering never logs through the host");
    Require(output.Stop() == MC_OK, "stop output");
    Require(report.find("3 underrun frames") != std::string::npos &&
            report.find("max callback lateness 49.96 ms") != std::string::npos &&
            report.find("0 implausible timestamps") != std::string::npos,
        "distinguish midstream silence from late pulls and invalid timestamps");
}
