#include <plugins/coreaudioout/CoreAudioOut.h>
#include "../../support/plugins/OutputContract.h"

#include <CoreAudio/CoreAudio.h>
#include <array>

using output_contract::Require;

namespace {
    /* stand in for the device and capture the callback registered by `Prepare()`.
    the test chooses exactly how many frames the device requests at each step. */
    AURenderCallbackStruct render {};
    int component;
    int unit;

    template<size_t Samples>
    void checkRender(const std::array<float, Samples>& expected) {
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
        Require(render.inputProc(render.inputProcRefCon, &flags, &timestamp, 0, Samples / 2, &buffers) == noErr,
            "render callback succeeds");
        Require(actual == expected, "rendered stereo samples have the expected order, gain, and silence");
    }
}

extern "C" {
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
    OSStatus AudioOutputUnitStart(AudioUnit) { return noErr; }
    OSStatus AudioOutputUnitStop(AudioUnit) { return noErr; }
    OSStatus AudioComponentInstanceDispose(AudioComponentInstance) { return noErr; }
}

int main() {
    CoreAudioOut output;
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
    Require(output.Stop() == MC_OK, "stop output");
}
