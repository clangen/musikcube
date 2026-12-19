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

#pragma once

#include <musikcore/plugin/output.hpp>
#include <plugins/common/OutputTimingEstimator.h>
#include <AudioUnit/AudioUnit.h>
#include <vector>
#include <atomic>

/* the engine fills a PCM ring. the output unit pulls frames from it at the device cadence. */
class CoreAudioOut {
public:
    explicit CoreAudioOut(const mc_plugin_services* services = nullptr,
        musik::plugins::OutputTimingEstimator::TimeSource& clock = musik::plugins::OutputTimingEstimator::Now);
    CoreAudioOut(const CoreAudioOut&) = delete;
    CoreAudioOut(CoreAudioOut&&) = delete;
    ~CoreAudioOut() = default;

    CoreAudioOut& operator=(const CoreAudioOut&) = delete;
    CoreAudioOut& operator=(CoreAudioOut&&) = delete;

    mc_result Prepare(const mc_output_options&, const mc_output_callbacks&);
    mc_result QueueAudioBuffer(const mc_output_buffer&) noexcept;
    mc_result Pause();
    mc_result Resume();
    mc_result SetVolume(double);
    double GetVolume() const;
    mc_result Stop() noexcept;
    mc_result Drain();
    mc_result Flush();
    mc_result GetTiming(mc_output_timing& timing) const noexcept { return this->timingEstimator.Read(timing); }

    static mc_result VisitDevices(mc_output_device_fn read, void* data);
    static mc_result ReadDefaultDevice(mc_output_device_fn read, void* data);
    mc_result GetDefaultFormat(mc_string_view device, mc_audio_format& format);

private:
    static constexpr unsigned Rendering = 1;
    static constexpr unsigned Flushing = 2;

    static OSStatus Render(void*, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32,
        UInt32, AudioBufferList*) noexcept;
    uint64_t PresentationDelay(const AudioTimeStamp& timestamp, uint64_t period) noexcept;
    void ReportPlayback() noexcept;
    void ResetRing() noexcept;
    void NotifyDrainWaiter() noexcept;
    void FinishProducer() noexcept;

    const mc_plugin_host* host;
    AudioUnit unit = nullptr;
    musik::plugins::OutputTimingEstimator timingEstimator;
    mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
    mc_output_callbacks callbacks = MC_OUTPUT_CALLBACKS_DEFAULT;
    std::vector<float> samples;
    size_t capacity = 0;
    std::atomic<uint64_t> written { 0 };
    std::atomic<uint64_t> read { 0 };
    /* absolute read position at which the last rejected write fits. */
    std::atomic<uint64_t> readyAtReadFrame { 0 };
    std::atomic<unsigned> renderState { 0 };
    std::atomic<bool> draining { false };
    std::atomic<unsigned> producers { 0 };
    std::atomic<bool> stopped { true };
    std::atomic<bool> paused { false };
    std::atomic<double> volume { 1.0 };
    std::atomic<uint64_t> drainNotifications { 0 };

    /* only the render thread updates these while playing. the timeout
    probe can sample the atomic counters while the device is still live. */
    uint64_t nextCallback = 0;
    uint64_t trailingSilence = 0;
    std::atomic<uint64_t> renderCalls { 0 };
    std::atomic<uint64_t> requestedFrames { 0 };
    std::atomic<uint64_t> maxLateness { 0 };
    std::atomic<uint64_t> underrunFrames { 0 };
    std::atomic<uint64_t> rejectedTimestamps { 0 };
};
