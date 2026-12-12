/* SPDX-License-Identifier: BSD-3-Clause */

#include "AsioOutput.h"
#include "AsioDevices.h"
#include "AsioPcm.h"

#include <musikcore/plugin/output.hpp>
#include <plugins/common/OutputTimingEstimator.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>

namespace {
    using Microsoft::WRL::ComPtr;
    using musik::plugins::OutputTimingEstimator;
    using asio::Apartment;
    using asio::Device;
    using asio::SampleFormat;
    using Event = std::unique_ptr<void, decltype(&CloseHandle)>;

    [[noreturn]] void fatal(const char* message) noexcept {
        std::fputs(message, stderr);
        std::terminate();
    }

    /* ASIO callbacks have no context pointer. reserve the driver for the lifetime
    of its stream, and keep the callback target installed through disposal. */
    std::mutex driverMutex;

    class AsioOutput {
    public:
        ~AsioOutput() noexcept { this->Stop(); }

        static mc_result VisitDevices(mc_output_device_fn read, void* context) {
            return asio::VisitDevices(read, context);
        }

        static mc_result ReadDefaultDevice(mc_output_device_fn read, void* context) {
            return asio::ReadDefaultDevice(read, context);
        }

        mc_result GetDefaultFormat(mc_string_view id, mc_audio_format& result) {
            Device device;
            const auto found = asio::FindDevice(id, device);
            if (found != MC_OK) {
                return found;
            }
            std::lock_guard lock(this->lifecycleMutex);
            if (this->status.load() == MC_OK && device.name == this->device.name) {
                result = this->format;
                return MC_OK;
            }
            std::unique_lock ownership(driverMutex, std::try_to_lock);
            if (!ownership) {
                return MC_ERROR_BUSY;
            }
            return asio::ProbeFormat(device, result);
        }

        mc_result Prepare(const mc_output_options& options, const mc_output_callbacks& callbacks) {
            std::lock_guard lock(this->lifecycleMutex);
            if (options.format.channels > MaxChannels) {
                return MC_ERROR_UNSUPPORTED;
            }
            Device device;
            const auto found = asio::FindDevice({ options.device_id, options.device_id ? std::strlen(options.device_id) : 0 }, device);
            if (found != MC_OK) {
                return found;
            }
            this->device = std::move(device);
            this->format = options.format;
            this->callbacks = callbacks;
            this->capacity = options.queue_capacity_frames ? options.queue_capacity_frames : DefaultCapacity;
            this->volume.store(static_cast<float>(options.initial_volume));
            this->paused.store(false);
            return this->StartWorker();
        }

        mc_result QueueAudioBuffer(const mc_output_buffer& buffer) noexcept {
            std::lock_guard lock(this->producerMutex);
            const auto status = this->status.load();
            if (status != MC_OK) {
                return status;
            }
            const auto frames = buffer.pcm.frame_count;
            if (frames > this->capacity) {
                return MC_ERROR_BUFFER_TOO_SMALL;
            }
            if (!this->CanQueue(frames)) {
                this->waitingFrames.store(frames);
                /* the driver may have freed space before the request became visible. */
                if (!this->CanQueue(frames)) {
                    return MC_ERROR_QUEUE_FULL;
                }
            }
            this->waitingFrames.store(0);
            const auto head = this->head.load(std::memory_order_relaxed);
            this->slots[head % SlotCount] = { buffer.pcm.data, frames, buffer.token };
            this->timing.Submit(frames);
            this->queuedFrames.fetch_add(frames);
            this->head.store(head + 1, std::memory_order_release);
            return MC_OK;
        }

        mc_result Pause() { return this->SetPaused(true); }
        mc_result Resume() { return this->SetPaused(false); }

        mc_result SetVolume(double volume) {
            this->volume.store(static_cast<float>(volume));
            return MC_OK;
        }

        double GetVolume() const { return this->volume.load(); }

        mc_result Stop() noexcept {
            std::lock_guard lock(this->lifecycleMutex);
            this->StopWorker();
            return MC_OK;
        }

        mc_result Flush() {
            std::lock_guard lock(this->lifecycleMutex);
            const auto status = this->status.load();
            if (status != MC_OK) {
                return status;
            }
            this->StopWorker();
            return this->StartWorker();
        }

        mc_result Drain() {
            const auto generation = this->generation.load();
            auto progressTime = OutputTimingEstimator::Now();
            uint64_t previousFrames = 0;
            for (;;) {
                const auto status = this->status.load();
                if (generation != this->generation.load()) {
                    return MC_ERROR_CANCELLED;
                }
                if (status != MC_OK) {
                    return status;
                }
                mc_output_timing snapshot = MC_OUTPUT_TIMING_DEFAULT;
                if (this->timing.Read(snapshot) == MC_OK) {
                    if (generation != this->generation.load()) {
                        return MC_ERROR_CANCELLED;
                    }
                    if (snapshot.queued_seconds == 0) {
                        return MC_OK;
                    }
                    if (this->paused.load()) {
                        return MC_ERROR_IN_FLIGHT;
                    }
                    if (snapshot.frames_played_by_driver != previousFrames) {
                        previousFrames = snapshot.frames_played_by_driver;
                        progressTime = OutputTimingEstimator::Now();
                    }
                }
                if (OutputTimingEstimator::Now() - progressTime > 5'000'000'000ULL) {
                    return MC_ERROR_IO;
                }
                /* the last PCM can become audible without another callback. */
                if (WaitForSingleObject(this->drainEvent.get(), 20) == WAIT_FAILED) {
                    return MC_ERROR_IO;
                }
            }
        }

        mc_result GetTiming(mc_output_timing& result) const noexcept { return this->timing.Read(result); }

    private:
        static constexpr size_t MaxChannels = 2;
        static constexpr size_t SlotCount = 32;
        static constexpr size_t DefaultCapacity = 32768;

        struct Slot {
            const float* data;
            size_t frames;
            uint64_t token;
        };

        static void BufferSwitch(long index, ASIOBool) noexcept {
            auto* self = active.load();
            if (self && self->rendering.load()) {
                self->Render(index);
            }
        }

        static ASIOTime* BufferSwitchTimeInfo(ASIOTime*, long index, ASIOBool direct) noexcept {
            BufferSwitch(index, direct);
            return nullptr;
        }

        static void SampleRateChanged(ASIOSampleRate rate) noexcept {
            auto* self = active.load();
            if (self && self->rendering.load() && rate != self->format.sample_rate) {
                self->RequestReset();
            }
        }

        static long Message(long selector, long value, void*, double*) noexcept {
            switch (selector) {
                case kAsioSelectorSupported:
                    return value == kAsioEngineVersion || value == kAsioResetRequest || value == kAsioResyncRequest ||
                        value == kAsioLatenciesChanged || value == kAsioSupportsTimeInfo ||
                        value == kAsioBufferSizeChange;
                case kAsioEngineVersion:
                    return 2;
                case kAsioSupportsTimeInfo:
                    return 1;
                case kAsioResetRequest:
                case kAsioResyncRequest:
                case kAsioBufferSizeChange:
                case kAsioLatenciesChanged:
                    if (auto* self = active.load(); self && self->rendering.load()) {
                        self->RequestReset();
                    }
                    return 1;
                default:
                    return 0;
            }
        }

        void RequestReset() noexcept {
            this->resetRequested.store(true);
            if (!SetEvent(this->stopEvent.get())) {
                fatal("ASIO output: could not signal driver reset\n");
            }
        }

        bool CanQueue(size_t frames) const noexcept {
            return this->head.load() - this->tail.load() < SlotCount &&
                frames <= this->capacity - this->queuedFrames.load();
        }

        void Render(long index) noexcept {
            if (index != 0 && index != 1) {
                this->RequestReset();
                return;
            }
            const auto now = OutputTimingEstimator::Now();
            const auto channels = this->format.channels;
            const auto gain = this->volume.load(std::memory_order_relaxed);
            /* a callback already in flight at pause must leave new submissions queued. */
            const auto head = this->head.load(std::memory_order_acquire);
            size_t copied = 0;
            if (!this->paused.load() && !this->resetRequested.load()) {
                while (copied < this->bufferFrames) {
                    const auto tail = this->tail.load(std::memory_order_relaxed);
                    if (tail == head) {
                        break;
                    }
                    const auto& slot = this->slots[tail % SlotCount];
                    const size_t count = std::min(this->bufferFrames - copied, slot.frames - this->offset);
                    for (size_t channel = 0; channel < channels; ++channel) {
                        auto* target = static_cast<uint8_t*>(this->buffers[channel].buffers[index]);
                        const auto format = this->sampleFormats[channel];
                        asio::WriteChannel(target + copied * format.bytes, slot.data + this->offset * channels + channel,
                            count, channels, gain, format);
                    }
                    copied += count;
                    this->offset += count;
                    this->queuedFrames.fetch_sub(count);
                    if (this->offset == slot.frames) {
                        const auto token = slot.token;
                        this->offset = 0;
                        this->tail.store(tail + 1, std::memory_order_release);
                        this->callbacks.completed(this->callbacks.context, token, MC_OK);
                    }
                }
            }
            for (size_t channel = 0; channel < channels; ++channel) {
                const auto bytes = this->sampleFormats[channel].bytes;
                auto* target = static_cast<uint8_t*>(this->buffers[channel].buffers[index]);
                std::memset(target + copied * bytes, 0, (this->bufferFrames - copied) * bytes);
            }
            if (this->notifyOutputReady) {
                this->driver->outputReady();
            }
            if (copied) {
                this->scheduledFrames += copied;
                /* ASIO reports the latency to the first sample of this buffer. */
                const auto delay = (this->latencyFrames + copied) * 1'000'000'000ULL / this->format.sample_rate;
                this->timing.Publish(this->scheduledFrames, now + delay);
                SetEvent(this->drainEvent.get());
            }
            auto waiting = this->waitingFrames.load();
            if (waiting && this->CanQueue(waiting) && this->waitingFrames.compare_exchange_strong(waiting, 0)) {
                this->callbacks.ready(this->callbacks.context);
            }
        }

        mc_result SetPaused(bool paused) {
            std::lock_guard lock(this->producerMutex);
            const auto status = this->status.load();
            if (status == MC_OK) {
                this->paused.store(paused);
                SetEvent(this->drainEvent.get());
            }
            return status;
        }

        mc_result StartWorker() {
            if (!this->stopEvent || !this->drainEvent || !ResetEvent(this->stopEvent.get())) {
                return MC_ERROR_IO;
            }
            this->resetRequested.store(false);
            std::promise<mc_result> started;
            auto result = started.get_future();
            this->worker = std::thread(&AsioOutput::Run, this, std::move(started));
            const auto status = result.get();
            if (status != MC_OK) {
                this->worker.join();
            }
            return status;
        }

        void StopWorker() noexcept {
            {
                std::lock_guard lock(this->producerMutex);
                this->status.store(MC_ERROR_CANCELLED);
                this->generation.fetch_add(1);
            }
            if (this->worker.joinable()) {
                if (!SetEvent(this->stopEvent.get())) {
                    fatal("ASIO output: could not signal driver shutdown\n");
                }
                this->worker.join();
            }
            SetEvent(this->drainEvent.get());
        }

        mc_result Configure() {
            auto result = asio::OpenDriver(this->device, this->driver);
            if (result != MC_OK) {
                return result;
            }
            long inputs = 0;
            long outputs = 0;
            if (this->driver->getChannels(&inputs, &outputs) != ASE_OK) {
                return MC_ERROR_IO;
            }
            if (outputs < static_cast<long>(this->format.channels)) {
                return MC_ERROR_UNSUPPORTED;
            }
            double currentRate = 0;
            const double sampleRate = this->format.sample_rate;
            if ((this->driver->getSampleRate(&currentRate) != ASE_OK || currentRate != sampleRate) &&
                this->driver->setSampleRate(sampleRate) != ASE_OK)
            {
                return MC_ERROR_UNSUPPORTED;
            }
            long minimum = 0;
            long maximum = 0;
            long preferred = 0;
            long granularity = 0;
            if (this->driver->getBufferSize(&minimum, &maximum, &preferred, &granularity) != ASE_OK || preferred <= 0 ||
                preferred < minimum || preferred > maximum)
            {
                return MC_ERROR_IO;
            }
            this->bufferFrames = preferred;
            for (size_t channel = 0; channel < this->format.channels; ++channel) {
                ASIOChannelInfo info {};
                info.channel = static_cast<long>(channel);
                if (this->driver->getChannelInfo(&info) != ASE_OK) {
                    return MC_ERROR_IO;
                }
                const auto format = asio::GetSampleFormat(info.type);
                if (!format.bytes) {
                    return MC_ERROR_UNSUPPORTED;
                }
                this->sampleFormats[channel] = format;
                this->buffers[channel] = { ASIOFalse, static_cast<long>(channel), {} };
            }
            this->notifyOutputReady = this->driver->outputReady() == ASE_OK;
            if (this->driver->createBuffers(
                    this->buffers.data(), this->format.channels, preferred, &this->driverCallbacks) != ASE_OK)
            {
                return MC_ERROR_IO;
            }
            this->buffersCreated = true;
            for (size_t channel = 0; channel < this->format.channels; ++channel) {
                for (auto* buffer : this->buffers[channel].buffers) {
                    if (!buffer) {
                        return MC_ERROR_IO;
                    }
                    std::memset(buffer, 0, this->bufferFrames * this->sampleFormats[channel].bytes);
                }
            }
            long inputLatency = 0;
            long outputLatency = 0;
            this->latencyFrames =
                this->driver->getLatencies(&inputLatency, &outputLatency) == ASE_OK && outputLatency >= 0
                ? static_cast<size_t>(outputLatency)
                : this->bufferFrames;
            this->timing.Reset(this->format.sample_rate);
            this->scheduledFrames = 0;
            this->rendering.store(true);
            this->started = this->driver->start() == ASE_OK;
            return this->started ? MC_OK : MC_ERROR_IO;
        }

        void Run(std::promise<mc_result> ready) noexcept {
            std::unique_lock ownership(driverMutex, std::try_to_lock);
            if (!ownership) {
                ready.set_value(MC_ERROR_BUSY);
                return;
            }
            Apartment apartment;
            if (!apartment.Available()) {
                ready.set_value(MC_ERROR_IO);
                return;
            }
            active.store(this);
            const auto configured = this->Configure();
            if (configured == MC_OK) {
                this->status.store(MC_OK);
            }
            ready.set_value(configured);
            if (configured == MC_OK) {
                this->WaitForStop();
            }
            const auto completion = this->resetRequested.load() ? MC_ERROR_IO : MC_ERROR_CANCELLED;
            {
                std::lock_guard lock(this->producerMutex);
                this->status.store(completion);
            }
            this->rendering.store(false);
            if (this->started && this->driver->stop() != ASE_OK) {
                fatal("ASIO output: driver failed to stop\n");
            }
            if (this->buffersCreated && this->driver->disposeBuffers() != ASE_OK) {
                fatal("ASIO output: driver failed to dispose buffers\n");
            }
            this->started = false;
            this->buffersCreated = false;
            this->driver.Reset();
            active.store(nullptr);
            auto tail = this->tail.load();
            const auto head = this->head.load();
            while (tail != head) {
                this->callbacks.completed(this->callbacks.context, this->slots[tail % SlotCount].token, completion);
                ++tail;
            }
            this->tail.store(head);
            this->offset = 0;
            this->queuedFrames.store(0);
            this->timing.Reset(0);
            if (this->waitingFrames.exchange(0)) {
                this->callbacks.ready(this->callbacks.context);
            }
            SetEvent(this->drainEvent.get());
        }

        void WaitForStop() noexcept {
            const HANDLE stop = this->stopEvent.get();
            for (;;) {
                const auto result = MsgWaitForMultipleObjects(1, &stop, FALSE, INFINITE, QS_ALLINPUT);
                if (result == WAIT_OBJECT_0) {
                    return;
                }
                if (result != WAIT_OBJECT_0 + 1) {
                    this->resetRequested.store(true);
                    return;
                }
                MSG message {};
                while (WaitForSingleObject(stop, 0) == WAIT_TIMEOUT && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
                {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
            }
        }

        inline static std::atomic<AsioOutput*> active { nullptr };
        std::mutex lifecycleMutex;
        std::mutex producerMutex;
        std::thread worker;
        Event stopEvent { CreateEventW(nullptr, TRUE, FALSE, nullptr), CloseHandle };
        Event drainEvent { CreateEventW(nullptr, FALSE, FALSE, nullptr), CloseHandle };
        Device device;
        mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
        mc_output_callbacks callbacks = MC_OUTPUT_CALLBACKS_DEFAULT;
        std::atomic<mc_result> status { MC_ERROR_CANCELLED };
        std::atomic<uint64_t> generation { 0 };
        std::atomic<bool> rendering { false };
        std::atomic<bool> paused { false };
        std::atomic<bool> resetRequested { false };
        std::atomic<float> volume { 1.0f };
        std::array<Slot, SlotCount> slots {};
        std::atomic<size_t> head { 0 };
        std::atomic<size_t> tail { 0 };
        std::atomic<size_t> queuedFrames { 0 };
        std::atomic<size_t> waitingFrames { 0 };
        size_t capacity = DefaultCapacity;
        size_t offset = 0;
        ComPtr<IASIO> driver;
        ASIOCallbacks driverCallbacks { BufferSwitch, SampleRateChanged, Message, BufferSwitchTimeInfo };
        bool buffersCreated = false;
        bool started = false;
        bool notifyOutputReady = false;
        size_t bufferFrames = 0;
        size_t latencyFrames = 0;
        std::array<ASIOBufferInfo, MaxChannels> buffers {};
        std::array<SampleFormat, MaxChannels> sampleFormats {};
        uint64_t scheduledFrames = 0;
        OutputTimingEstimator timing;
    };
}

mc_result asio::RegisterOutput(const mc_plugin_host& host) noexcept {
    return musik::core::plugin::RegisterOutput<AsioOutput>(host);
}
