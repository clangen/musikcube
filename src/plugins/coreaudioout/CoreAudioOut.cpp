//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2007-2016 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "CoreAudioOut.h"
#include <CoreAudio/CoreAudio.h>
#include <CoreAudio/HostTime.h>
#include <CoreFoundation/CoreFoundation.h>
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace {
    constexpr uint64_t nanosPerSecond = 1'000'000'000;
    const auto maxPresentationLead = AudioConvertNanosToHostTime(
        musik::plugins::OutputTimingEstimator::MaxPresentationLeadSeconds * nanosPerSecond);

    /* CF strings are not guaranteed to expose a direct UTF-8 pointer. copy
    through the conversion API and release every retained property value. */
    std::string stringProperty(AudioDeviceID device, AudioObjectPropertySelector selector) {
        const AudioObjectPropertyAddress property { selector, kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain };
        CFStringRef value = nullptr;
        UInt32 bytes = sizeof(value);
        if (AudioObjectGetPropertyData(device, &property, 0, nullptr, &bytes, &value) != noErr || !value) {
            return {};
        }
        const auto length = CFStringGetMaximumSizeForEncoding(CFStringGetLength(value), kCFStringEncodingUTF8) + 1;
        std::string text(static_cast<size_t>(length), '\0');
        const bool copied = CFStringGetCString(value, text.data(), length, kCFStringEncodingUTF8);
        CFRelease(value);
        if (!copied) {
            return {};
        }
        text.resize(std::strlen(text.c_str()));
        return text;
    }

    AudioDeviceID defaultDevice() {
        const AudioObjectPropertyAddress property { kAudioHardwarePropertyDefaultOutputDevice,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        AudioDeviceID device = kAudioObjectUnknown;
        UInt32 bytes = sizeof(device);
        AudioObjectGetPropertyData(kAudioObjectSystemObject, &property, 0, nullptr, &bytes, &device);
        return device;
    }

    bool hasOutput(AudioDeviceID device) {
        const AudioObjectPropertyAddress property { kAudioDevicePropertyStreamConfiguration,
            kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
        UInt32 bytes = 0;
        if (AudioObjectGetPropertyDataSize(device, &property, 0, nullptr, &bytes) != noErr ||
            bytes < sizeof(AudioBufferList))
        {
            return false;
        }
        std::vector<unsigned char> storage(bytes);
        auto* buffers = reinterpret_cast<AudioBufferList*>(storage.data());
        if (AudioObjectGetPropertyData(device, &property, 0, nullptr, &bytes, buffers) != noErr) {
            return false;
        }
        for (UInt32 i = 0; i < buffers->mNumberBuffers; ++i) {
            if (buffers->mBuffers[i].mNumberChannels) {
                return true;
            }
        }
        return false;
    }

    mc_result visitDevice(AudioDeviceID device, mc_output_device_fn read, void* data) {
        if (device == kAudioObjectUnknown || !hasOutput(device)) {
            return MC_ERROR_NOT_FOUND;
        }
        const auto id = stringProperty(device, kAudioDevicePropertyDeviceUID);
        const auto name = stringProperty(device, kAudioObjectPropertyName);
        if (id.empty() || name.empty()) {
            return MC_ERROR_NOT_FOUND;
        }
        const mc_output_device item { id.c_str(), name.c_str() };
        read(data, &item);
        return MC_OK;
    }

    AudioDeviceID findDevice(mc_string_view id) {
        if (!id.length) {
            return defaultDevice();
        }
        const AudioObjectPropertyAddress property { kAudioHardwarePropertyTranslateUIDToDevice,
            kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        CFStringRef uid = CFStringCreateWithBytes(
            kCFAllocatorDefault, reinterpret_cast<const UInt8*>(id.data), id.length, kCFStringEncodingUTF8, false);
        if (!uid) {
            return kAudioObjectUnknown;
        }
        AudioDeviceID device = kAudioObjectUnknown;
        UInt32 bytes = sizeof(device);
        const auto result =
            AudioObjectGetPropertyData(kAudioObjectSystemObject, &property, sizeof(uid), &uid, &bytes, &device);
        CFRelease(uid);
        return result == noErr ? device : kAudioObjectUnknown;
    }
}

CoreAudioOut::CoreAudioOut(
    const mc_plugin_services* services, musik::plugins::OutputTimingEstimator::TimeSource& clock)
: host(services ? services->host : nullptr)
, timingEstimator(clock)
{
}

void CoreAudioOut::ResetRing() noexcept {
    this->read.store(0);
    this->written.store(0);
    this->readyAtReadFrame.store(0);
    this->nextCallback = 0;
    this->trailingSilence = 0;
    this->timingEstimator.Reset(this->format.sample_rate);
}

mc_result CoreAudioOut::Prepare(const mc_output_options& options, const mc_output_callbacks& callbacks) {
    auto device = findDevice({ options.device_id, options.device_id ? std::strlen(options.device_id) : 0 });
    if (device == kAudioObjectUnknown) {
        return MC_ERROR_NOT_FOUND;
    }
    this->format = options.format;
    this->callbacks = callbacks;
    this->capacity = options.queue_capacity_frames ? options.queue_capacity_frames : 32768;
    if (this->capacity > std::numeric_limits<UInt32>::max() / options.format.channels / sizeof(float)) {
        return MC_ERROR_BUFFER_TOO_SMALL;
    }
    this->samples.resize(this->capacity * options.format.channels);
    AudioStreamBasicDescription format {};
    format.mSampleRate = options.format.sample_rate;
    format.mFormatID = kAudioFormatLinearPCM;
    format.mFormatFlags = kAudioFormatFlagsNativeFloatPacked;
    format.mFramesPerPacket = 1;
    format.mChannelsPerFrame = options.format.channels;
    format.mBitsPerChannel = 32;
    format.mBytesPerFrame = options.format.channels * sizeof(float);
    format.mBytesPerPacket = format.mBytesPerFrame;
    AudioComponentDescription description {};
    description.componentType = kAudioUnitType_Output;
    description.componentSubType = options.device_id && *options.device_id ? kAudioUnitSubType_HALOutput : kAudioUnitSubType_DefaultOutput;
    description.componentManufacturer = kAudioUnitManufacturer_Apple;
    const auto component = AudioComponentFindNext(nullptr, &description);
    if (!component || AudioComponentInstanceNew(component, &this->unit) != noErr) {
        return MC_ERROR_IO;
    }
    if (options.device_id && *options.device_id && AudioUnitSetProperty(this->unit, kAudioOutputUnitProperty_CurrentDevice,
        kAudioUnitScope_Global, 0, &device, sizeof(device)) != noErr)
    {
        return MC_ERROR_IO;
    }
    AURenderCallbackStruct callback {
        .inputProc = Render,
        .inputProcRefCon = this,
    };
    this->volume.store(options.initial_volume);
    this->ResetRing();
    if (AudioUnitSetProperty(this->unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0,
            &format, sizeof(format)) != noErr ||
        AudioUnitSetProperty(this->unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0,
            &callback, sizeof(callback)) != noErr ||
        AudioUnitInitialize(this->unit) != noErr || AudioOutputUnitStart(this->unit) != noErr)
    {
        return MC_ERROR_IO;
    }
    this->paused.store(false);
    this->stopped.store(false);
    return MC_OK;
}

mc_result CoreAudioOut::QueueAudioBuffer(const mc_output_buffer& block) noexcept {
    /* Stop closes admission before waiting for producer calls, so a caller
    that arrives late cannot touch a unit being disposed. */
    this->producers.fetch_add(1);
    if (this->stopped.load()) {
        this->FinishProducer();
        return MC_ERROR_CANCELLED;
    }
    const auto& pcm = block.pcm;
    if (pcm.format.sample_rate != this->format.sample_rate || pcm.format.channels != this->format.channels) {
        this->FinishProducer();
        return MC_ERROR_INVALID_ARGUMENT;
    }
    if (pcm.frame_count > this->capacity) {
        this->FinishProducer();
        return MC_ERROR_BUFFER_TOO_SMALL;
    }
    const auto written = this->written.load(std::memory_order_relaxed);
    if (written - this->read.load(std::memory_order_acquire) > this->capacity - pcm.frame_count) {
        const auto requiredRead = written - (this->capacity - pcm.frame_count);
        this->readyAtReadFrame.store(requiredRead);
        /* the device may have crossed the threshold before we registered it.
        recheck before sleeping. these operations and the matching pair in
        `Render()` share one atomic order so both sides cannot miss each other. */
        if (this->read.load() < requiredRead) {
            this->FinishProducer();
            return MC_ERROR_QUEUE_FULL;
        }
    }
    const auto offset = written % this->capacity;
    const auto first = std::min<size_t>(this->capacity - offset, pcm.frame_count);
    const auto channels = pcm.format.channels;
    std::copy_n(pcm.data, first * channels, this->samples.data() + offset * channels);
    std::copy_n(pcm.data + first * channels, (pcm.frame_count - first) * channels, this->samples.data());
    this->timingEstimator.Submit(pcm.frame_count);
    this->written.store(written + pcm.frame_count, std::memory_order_release);
    this->callbacks.completed(this->callbacks.context, block.token, MC_OK);
    this->FinishProducer();
    return MC_OK;
}

uint64_t CoreAudioOut::PresentationDelay(const AudioTimeStamp& timestamp, uint64_t period) noexcept {
    if (timestamp.mFlags & kAudioTimeStampHostTimeValid) {
        const auto now = AudioGetCurrentHostTime();
        if (timestamp.mHostTime >= now) {
            const auto lead = timestamp.mHostTime - now;
            if (lead <= maxPresentationLead) {
                return AudioConvertHostTimeToNanos(lead);
            }
            this->rejectedTimestamps.fetch_add(1, std::memory_order_relaxed);
        }
    }
    /* without a usable presentation timestamp, estimate one device pull
    of lead. never extend the audible tail by the length of a clock jump. */
    return period;
}

OSStatus CoreAudioOut::Render(void* context, AudioUnitRenderActionFlags*, const AudioTimeStamp* timestamp,
    UInt32, UInt32 frames, AudioBufferList* buffers) noexcept
{
    auto& output = *static_cast<CoreAudioOut*>(context);
    auto* destination = static_cast<float*>(buffers->mBuffers[0].mData);
    const auto channels = output.format.channels;
    unsigned idle = 0;
    if (!output.renderState.compare_exchange_strong(idle, Rendering)) {
        /* a seek owns the ring. give the device silence without waiting. */
        std::fill_n(destination, size_t(frames) * channels, 0.0f);
        return noErr;
    }
    const auto read = output.read.load(std::memory_order_relaxed);
    const auto count = std::min<uint64_t>(frames, output.written.load(std::memory_order_acquire) - read);
    const auto now = output.timingEstimator.CurrentTime();
    const auto period = frames * nanosPerSecond / output.format.sample_rate;
    output.renderCalls.fetch_add(1, std::memory_order_relaxed);
    output.requestedFrames.fetch_add(frames, std::memory_order_relaxed);
    if (output.nextCallback && now > output.nextCallback) {
        const auto late = now - output.nextCallback;
        if (late > output.maxLateness.load(std::memory_order_relaxed)) {
            output.maxLateness.store(late, std::memory_order_relaxed);
        }
    }
    output.nextCallback = now + period;

    /* silence before startup and after the last frame is normal. only
    count missing frames between two pulls that both supplied audio. */
    if (count && output.trailingSilence) {
        output.underrunFrames.fetch_add(output.trailingSilence, std::memory_order_relaxed);
        output.trailingSilence = 0;
    }
    if (read || count) {
        output.trailingSilence += frames - count;
    }
    if (count) {
        const auto offset = read % output.capacity;
        const auto first = std::min(count, output.capacity - offset);
        std::copy_n(output.samples.data() + offset * channels, first * channels, destination);
        std::copy_n(output.samples.data(), (count - first) * channels, destination + first * channels);
        const float gain = output.volume.load(std::memory_order_relaxed);
        if (gain != 1.0f) {
            for (size_t i = 0; i < count * channels; ++i) {
                destination[i] *= gain;
            }
        }

        /* the timestamp identifies when the first frame reaches the device. exclude underrun silence. */
        const auto delay = output.PresentationDelay(*timestamp, period);
        const auto end = now + delay + count * nanosPerSecond / output.format.sample_rate;
        output.timingEstimator.Publish(read + count, end);
        const auto nextRead = read + count;
        output.read.store(nextRead);
        const auto readyAt = output.readyAtReadFrame.load();
        if (read < readyAt && nextRead >= readyAt && output.callbacks.ready) {
            output.callbacks.ready(output.callbacks.context);
        }
    }
    std::fill_n(destination + count * channels, (frames - count) * channels, 0.0f);
    if (output.renderState.fetch_and(~Rendering) & Flushing) {
        output.renderState.notify_one();
    }
    if (output.draining.load()) {
        output.NotifyDrainWaiter();
    }
    return noErr;
}

void CoreAudioOut::FinishProducer() noexcept {
    this->producers.fetch_sub(1);
    this->producers.notify_all();
}

void CoreAudioOut::NotifyDrainWaiter() noexcept {
    this->drainNotifications.fetch_add(1);
    this->drainNotifications.notify_all();
}

/* called after the device stops pulling. keep formatting and host logging
off the render thread and out of the seek path. */
void CoreAudioOut::ReportPlayback() noexcept {
    const auto calls = this->renderCalls.exchange(0);
    const auto requested = this->requestedFrames.exchange(0);
    const auto missing = this->underrunFrames.exchange(0);
    const auto rejected = this->rejectedTimestamps.exchange(0);
    const auto late = this->maxLateness.exchange(0);
    this->nextCallback = 0;
    this->trailingSilence = 0;
    constexpr uint64_t reportLateness = 20'000'000;
    if (!this->host || !this->host->log || (!missing && !rejected && late < reportLateness)) {
        return;
    }
    char message[256];
    const auto length = std::snprintf(message, sizeof(message),
        "%u Hz, %llu callbacks, %llu requested frames, %llu underrun frames, "
        "max callback lateness %.2f ms, %llu implausible timestamps",
        this->format.sample_rate, calls, requested, missing, late / 1e6, rejected);
    if (length > 0 && static_cast<size_t>(length) < sizeof(message)) {
        constexpr char component[] = "CoreAudio";
        this->host->log(this->host->host_context, MC_LOG_WARNING,
            {
                .data = component,
                .length = sizeof(component) - 1,
            },
            {
                .data = message,
                .length = static_cast<size_t>(length),
            });
    }
}

mc_result CoreAudioOut::Stop() noexcept {
    const bool running = !this->stopped.exchange(true) && !this->paused.load();
    this->NotifyDrainWaiter();
    auto active = this->producers.load();
    while (active) {
        this->producers.wait(active);
        active = this->producers.load();
    }
    if (this->unit) {
        if (running && AudioOutputUnitStop(this->unit) != noErr) {
            return MC_ERROR_IO;
        }
        if (AudioComponentInstanceDispose(this->unit) != noErr) {
            return MC_ERROR_IO;
        }
        this->unit = nullptr;
        this->ReportPlayback();
    }
    this->timingEstimator.Reset(0);
    return MC_OK;
}

mc_result CoreAudioOut::Flush() {
    if (this->stopped.load()) {
        return MC_ERROR_CANCELLED;
    }

    /* queue and flush are serialized. exclude new pulls and let an admitted
    callback finish publishing its position before clearing the old timeline. */
    if (this->renderState.fetch_or(Flushing) & Rendering) {
        this->renderState.wait(Rendering | Flushing);
    }
    const bool waiting = this->read.load() < this->readyAtReadFrame.load();
    this->ResetRing();
    this->renderState.store(0);
    if (waiting && this->callbacks.ready) {
        this->callbacks.ready(this->callbacks.context);
    }
    return this->paused.load() ? this->Resume() : MC_OK;
}

mc_result CoreAudioOut::Pause() {
    if (AudioOutputUnitStop(this->unit) != noErr) {
        return MC_ERROR_IO;
    }
    this->timingEstimator.Pause();
    this->paused.store(true);
    this->ReportPlayback();
    return MC_OK;
}

mc_result CoreAudioOut::Resume() {
    this->timingEstimator.Resume();
    if (AudioOutputUnitStart(this->unit) != noErr) {
        this->timingEstimator.Pause();
        return MC_ERROR_IO;
    }
    this->paused.store(false);
    return MC_OK;
}

mc_result CoreAudioOut::SetVolume(double value) {
    this->volume.store(value);
    return MC_OK;
}

double CoreAudioOut::GetVolume() const {
    return this->volume.load();
}

mc_result CoreAudioOut::Drain() {
    this->draining.store(true);
    mc_result result = MC_OK;
    for (;;) {
        const auto observed = this->drainNotifications.load();
        if (this->stopped.load()) {
            result = MC_ERROR_CANCELLED;
            break;
        }
        /* pause shifts the presentation deadline. drain against the same
        audible cursor we report to the player. */
        auto timing = mc_output_timing MC_OUTPUT_TIMING_DEFAULT;
        if (this->read.load() == this->written.load() && this->GetTiming(timing) == MC_OK &&
            (timing.valid_flags & MC_OUTPUT_TIMING_PLAYED) && timing.queued_seconds == 0)
        {
            break;
        }
        if (this->paused.load()) {
            result = MC_ERROR_IN_FLIGHT;
            break;
        }
        this->drainNotifications.wait(observed);
    }
    this->draining.store(false);
    return result;
}

mc_result CoreAudioOut::VisitDevices(mc_output_device_fn read, void* data) {
    const AudioObjectPropertyAddress property { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain };
    UInt32 bytes = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &property, 0, nullptr, &bytes) != noErr) {
        return MC_ERROR_IO;
    }
    std::vector<AudioDeviceID> devices(bytes / sizeof(AudioDeviceID));
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &property, 0, nullptr, &bytes, devices.data()) != noErr) {
        return MC_ERROR_IO;
    }
    for (const auto device : devices) {
        visitDevice(device, read, data);
    }
    return MC_OK;
}

mc_result CoreAudioOut::ReadDefaultDevice(mc_output_device_fn read, void* data) {
    return visitDevice(defaultDevice(), read, data);
}

mc_result CoreAudioOut::GetDefaultFormat(mc_string_view id, mc_audio_format& format) {
    const auto device = findDevice(id);
    if (device == kAudioObjectUnknown) {
        return MC_ERROR_NOT_FOUND;
    }
    const AudioObjectPropertyAddress property { kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain };
    Float64 rate = 0;
    UInt32 bytes = sizeof(rate);
    if (AudioObjectGetPropertyData(device, &property, 0, nullptr, &bytes, &rate) != noErr || !std::isfinite(rate) ||
        rate < 1 || rate > UINT32_MAX)
    {
        return MC_ERROR_IO;
    }
    format = {
        .sample_rate = static_cast<uint32_t>(rate),
        .channels = 2,
        .channel_layout = 0,
    };
    return MC_OK;
}
