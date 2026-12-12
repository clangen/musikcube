#include "Output.h"
#include <musikcore/common/Contract.h>
#include <limits>
#include <algorithm>
#include <climits>
#include <cmath>
#include <chrono>

namespace musik { namespace core { namespace audio {
    namespace {
        std::atomic<size_t> activeInstances { 0 };
        constexpr size_t QueueBufferCount = 8;
        constexpr size_t MinimumQueueFrames = 4096;
        constexpr auto ControlWait = std::chrono::milliseconds(100);

        /* buffers can contain a short final block or a new track's format.
        read their properties once; only build the C view after checking that
        the claimed samples fit in storage and contain complete audio frames. */
        mc_result readPcmView(const Buffer& buffer, mc_pcm_view& pcm) {
            const auto rate = buffer.SampleRate();
            const auto channels = buffer.Channels();
            if (rate <= 0 || static_cast<uint64_t>(rate) > UINT32_MAX || channels <= 0) {
                return MC_ERROR_INVALID_ARGUMENT;
            }

            const auto samples = buffer.Samples();
            const auto capacity = buffer.Capacity();
            const auto data = buffer.BufferPointer();
            if (!data || samples <= 0 || capacity <= 0 || samples % channels != 0) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            if (samples > capacity) {
                return MC_ERROR_INVALID_ARGUMENT;
            }

            pcm = {
                .struct_size = sizeof(mc_pcm_view),
                .data = data,
                .frame_count = static_cast<size_t>(samples / channels),
                .format = {
                    .struct_size = sizeof(mc_audio_format),
                    .sample_rate = static_cast<uint32_t>(rate),
                    .channels = static_cast<uint32_t>(channels),
                    .channel_layout = 0,
                },
            };

            return MC_OK;
        }

        mc_string_view text(const std::string& value) {
            return {
                .data = value.data(),
                .length = value.size(),
            };
        }

        /* copy callback-scoped device text before the factory returns. */
        void MC_CALL collectDevice(void* context, const mc_output_device* device) {
            auto& list = *static_cast<std::vector<Output::Device>*>(context);
            list.push_back({
                .id = std::string(device->id ? device->id : ""),
                .name = std::string(device->name ? device->name : ""),
            });
        }
    }

    Output::Output()
    : visualization([this] {
        std::lock_guard lock(this->lifecycle);
        return this->ReadAudibleFrame();
    }) {
    }

    Output::Output(ffi::PluginRegistry::Capability<mc_output_factory> factory, std::string id, std::string name,
        std::string device, mc_plugin_settings_service settings)
    : factory(std::move(factory))
    , id(std::move(id))
    , name(std::move(name))
    , device(std::move(device))
    , settings(settings)
    , visualization([this] {
        std::lock_guard lock(this->lifecycle);
        return this->ReadAudibleFrame();
    })
    {
        this->services = this->factory.Services();
        if (this->settings.read_boolean) {
            this->services.settings = &this->settings;
        }
    }

    Output::Writer::Writer(Output& output, CompletionSink& sink)
    : output(output)
    , sink(sink)
    , lastWakeSeen(output.wakeCount.load())
    , lastFailureSeen(output.completionFailures.load()) {
    }

    Output::Writer::~Writer() {
        musik::contract::Assert(!this->HasPending(), "output writer destroyed before recycling completed buffers");
    }

    void Output::Writer::WaitForBufferChange() noexcept {
        /* remember notifications per writer so a callback between a failed
        attempt and this wait is seen by every track sharing the device. */
        this->output.wakeCount.wait(this->lastWakeSeen);
        this->lastWakeSeen = this->output.wakeCount.load();
    }

    bool Output::Writer::PrioritizeFailedCompletion() noexcept {
        const auto failures = this->output.completionFailures.load();
        if (failures == this->lastFailureSeen) {
            return false;
        }

        /* a failed driver can hold older buffers until the player stops it.
        move only the failed buffer past them, preserving audio order for
        progress and visualization. successful callbacks never need this scan. */
        for (size_t i = 1; i < this->pendingCount; ++i) {
            auto index = (this->firstPending + i) % CompletionCapacity;
            const auto slot = this->pendingSlots[index];
            const auto& completion = this->output.completions[slot];
            if (completion.token.load(std::memory_order_acquire) == Completion::Returned &&
                completion.outcome != MC_OK && completion.outcome != MC_ERROR_CANCELLED)
            {
                while (index != this->firstPending) {
                    const auto previous = (index + CompletionCapacity - 1) % CompletionCapacity;
                    this->pendingSlots[index] = this->pendingSlots[previous];
                    index = previous;
                }
                this->pendingSlots[this->firstPending] = slot;
                return true;
            }
        }
        this->lastFailureSeen = failures;
        return false;
    }

    void Output::Writer::ProcessCompletions() {
        while (this->HasPending()) {
            auto& completion = this->output.completions[this->pendingSlots[this->firstPending]];
            if (completion.token.load(std::memory_order_acquire) != Completion::Returned) {
                if (this->PrioritizeFailedCompletion()) {
                    continue;
                }
                break;
            }

            /* returned storage can be collected after a seek or stop. only
            completions from the current clock may advance its fallback cursor. */
            if (completion.outcome == MC_OK) {
                std::lock_guard lifecycle(this->output.lifecycle);
                this->output.playbackPosition.RecordReturnedBuffer(completion.bufferPosition);
            }
            auto* buffer = completion.buffer;
            const auto outcome = completion.outcome;
            this->firstPending = (this->firstPending + 1) % CompletionCapacity;
            --this->pendingCount;
            completion.token.store(Completion::Empty, std::memory_order_release);
            this->output.NotifyWriters();
            /* the worker owns error policy. a failed sink can stop its writer
            without a second stop hidden in completion collection. */
            this->sink.CompleteBuffer(buffer, outcome);
        }
    }

    bool Output::Writer::HasPending() const noexcept {
        return this->pendingCount != 0;
    }

    double Output::Writer::QueuedSeconds() const {
        std::unique_lock lock(this->output.lifecycle, std::try_to_lock);
        if (!lock || !this->output.prepared.load() || this->output.stopped.load()) {
            return 0;
        }
        mc_output_timing timing = MC_OUTPUT_TIMING_DEFAULT;
        const auto result = this->output.ReadTiming(timing);
        if (result == MC_OK && (timing.valid_flags & MC_OUTPUT_TIMING_QUEUED) &&
            std::isfinite(timing.queued_seconds) && timing.queued_seconds >= 0)
        {
            return timing.queued_seconds;
        }
        const auto audible = this->output.playbackPosition.UpdateAudibleFrame(result, timing);
        /* audio already on its way to the speakers buys no time for another write. */
        const double latency = result == MC_OK && (timing.valid_flags & MC_OUTPUT_TIMING_DEVICE_LATENCY)
            ? std::max(0.0, timing.device_latency_seconds)
            : 0.0;
        return audible ? std::max(0.0, this->output.playbackPosition.QueuedSeconds(*audible) - latency) : 0.0;
    }

    void Output::Writer::BeginTrack() {
        std::lock_guard lock(this->output.lifecycle);
        this->trackPosition = {};
    }

    std::optional<double> Output::Writer::GetPosition() const {
        std::unique_lock lifecycle(this->output.lifecycle, std::try_to_lock);
        if (!lifecycle.owns_lock()) {
            /* UI snapshots must not wait for a device opening or stopping. */
            return std::nullopt;
        }
        return this->trackPosition.GetSeconds(this->output.playbackPosition, this->output.ReadAudibleFrame());
    }

    mc_result Output::Writer::ResetForSeek() {
        std::lock_guard ordinary(this->output.ordinary);
        std::lock_guard lifecycle(this->output.lifecycle);
        if (this->revoked.load() || this->output.stopped.load()) {
            return MC_ERROR_CANCELLED;
        }
        /* keep reset and reopening one operation. an obsolete seek must never
        flush a replacement track or reopen admission after transport Stop. */
        const auto result = this->output.FlushBackend();
        if (result != MC_OK) {
            return result;
        }
        this->output.paused = false;
        this->output.NotifyWriters();
        return MC_OK;
    }

    mc_result Output::FlushBackend() {
        this->visualization.Reset();
        if (this->prepared.load() &&
            this->api->struct_size >= offsetof(mc_output_vtable, flush) + sizeof(this->api->flush) && this->api->flush)
        {
            const auto result = this->factory.Invoke([&](const auto&) {
                return this->api->flush(this->instance);
            });
            if (result == MC_ERROR_UNSUPPORTED) {
                this->StopBackend();
                return MC_OK;
            }
            else if (result != MC_OK) {
                return result;
            }
        }
        else {
            this->StopBackend();
            return MC_OK;
        }
        this->playbackPosition.Reset();
        return MC_OK;
    }

    mc_result Output::Writer::PrewarmOutput(const mc_audio_format& format, size_t frames) {
        std::lock_guard ordinary(this->output.ordinary);
        if (this->revoked.load() || this->output.stopped.load()) {
            return MC_ERROR_CANCELLED;
        }
        /* Another track may still own a prepared output. Leave it alone;
        ordinary queueing will negotiate its format at the transition. */
        if (this->output.prepared.load()) {
            return MC_OK;
        }
        mc_pcm_view pcm = MC_PCM_VIEW_DEFAULT;
        pcm.format = format;
        pcm.frame_count = frames;
        return this->output.Prepare(pcm, this->revoked);
    }

    mc_result Output::Writer::Drain() {
        std::lock_guard ordinary(this->output.ordinary);
        if (this->revoked.load() || this->output.stopped.load()) {
            return MC_ERROR_CANCELLED;
        }
        if (!this->output.prepared.load()) {
            return MC_OK;
        }
        const auto result = this->output.factory.Invoke([&](const auto&) {
            return this->output.api->drain(this->output.instance, nullptr);
        });
        return this->revoked.load() ? MC_ERROR_CANCELLED : result;
    }

    mc_result Output::Writer::StopAfterFailure() {
        /* ordinary may be held by a blocked write that needs this stop. the
        lifecycle lock orders revocation checks with reset and replacement. */
        std::lock_guard lifecycle(this->output.lifecycle);
        if (this->revoked.load()) {
            return MC_ERROR_CANCELLED;
        }
        this->output.stopped.store(true);
        this->output.StopBackend();
        this->output.NotifyWriters();
        return MC_OK;
    }

    void Output::Writer::Revoke() noexcept {
        this->revoked.store(true);
        this->output.NotifyWriters();
    }

    Output::~Output() {
        this->Stop();
        /* Stop interrupts a blocking queue/drain before joining ordinary calls. */
        std::lock_guard lock(this->ordinary);
        for (const auto& completion : this->completions) {
            musik::contract::Assert(completion.token.load() == Completion::Empty,
                "output destroyed before players recycled completed buffers");
        }
        if (this->instance) {
            this->factory.Invoke([&](const auto&) {
                this->api->destroy(this->instance);
                activeInstances.fetch_sub(1);
                return MC_OK;
            });
        }
    }

    size_t Output::InstanceCount() noexcept {
        return activeInstances.load();
    }

    std::vector<Output::Device> Output::Devices() const {
        std::vector<Device> devices;
        this->factory.Invoke([&](const auto& factory) {
            return factory.visit_devices(factory.context, collectDevice, &devices);
        });
        return devices;
    }

    std::string Output::PinnedDeviceId() const {
        std::lock_guard lock(this->ordinary);
        return this->device;
    }

    const std::string& Output::PlaybackDeviceId() const {
        if (!this->device.empty()) {
            for (const auto& candidate : this->Devices()) {
                if (candidate.id == this->device) {
                    return this->device;
                }
            }
        }
        /* a saved device can be unplugged between tracks. follow the system
        default until it returns, keeping the user's pin for next time. */
        static const std::string systemDefault;
        return systemDefault;
    }

    bool Output::SetDefaultDevice(const char* device) {
        const std::string requested = device ? device : "";
        if (!requested.empty()) {
            const auto devices = this->Devices();
            if (std::none_of(devices.begin(), devices.end(),
                    [&](const auto& item) {
                        return item.id == requested;
                    }))
            {
                return false;
            }
        }
        std::lock_guard lock(this->ordinary);
        if (this->prepared.load()) {
            return false;
        }
        this->device = requested;
        return true;
    }

    int Output::GetDefaultSampleRate() {
        std::lock_guard lock(this->ordinary);
        const auto& deviceId = this->PlaybackDeviceId();
        std::lock_guard lifecycle(this->lifecycle);
        if (this->EnsureInstance() != MC_OK) {
            return -1;
        }
        mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
        const auto result = this->factory.Invoke([&](const auto&) {
            return this->api->get_default_format(this->instance, text(deviceId), &format);
        });
        return result == MC_OK && format.sample_rate <= INT_MAX ? static_cast<int>(format.sample_rate) : -1;
    }

    void Output::StopBackend() {
        /* prevent old visual frames from appearing while the backend stops. */
        this->visualization.Reset();
        if (this->instance) {
            const auto result = this->factory.Invoke([&](const auto&) {
                return this->api->stop(this->instance);
            });
            musik::contract::Assert(result == MC_OK, "output Stop failed; callbacks and ownership are not safe");
        }
        this->prepared.store(false);
        /* returned buffers can still be collected after stop. their old reset
        IDs must not advance playback when new audio is queued. */
        this->playbackPosition.Reset();
    }

    void Output::FlushForReplacement() {
        auto ordinary = this->LockForControl();
        if (!ordinary.owns_lock()) {
            this->Stop();
            return;
        }
        std::lock_guard lock(this->lifecycle);
        if (this->prepared.load() && this->FlushBackend() != MC_OK) {
            this->StopBackend();
        }
        this->paused = false;
        this->NotifyWriters();
    }

    void Output::Stop() {
        this->stopped.store(true);
        std::lock_guard lock(this->lifecycle);
        /* a Resume already holding lifecycle may have overwritten the early
        admission closure while Stop waited. the final ordering belongs here. */
        this->stopped.store(true);
        this->StopBackend();
        this->NotifyWriters();
    }

    std::unique_lock<std::timed_mutex> Output::LockForControl() {
        /* give a normally paced block time to finish and give controls the
        next turn. a device can also hold a write indefinitely until Stop. */
        std::unique_lock lock(this->ordinary, std::try_to_lock);
        if (lock.owns_lock()) {
            return lock;
        }
        this->waitingControls.fetch_add(1);
        /* the caller checks owns_lock() after the wait. */
        (void) lock.try_lock_for(ControlWait);
        this->waitingControls.fetch_sub(1);
        this->NotifyWriters();
        return lock;
    }

    mc_result Output::SetPaused(bool pause) {
        auto ordinary = this->LockForControl();
        if (!ordinary.owns_lock()) {
            return MC_ERROR_IN_FLIGHT;
        }
        std::lock_guard lifecycle(this->lifecycle);
        if (this->prepared.load() && this->paused != pause) {
            const auto result = this->factory.Invoke([&](const auto&) {
                return pause ? this->api->pause(this->instance) : this->api->resume(this->instance);
            });
            if (result != MC_OK) {
                return result;
            }
        }
        this->visualization.SetPaused(pause);
        this->paused = pause;
        if (!pause) {
            this->stopped.store(false);
        }
        this->NotifyWriters();
        return MC_OK;
    }

    mc_result Output::Pause() {
        return this->SetPaused(true);
    }

    mc_result Output::Resume() {
        return this->SetPaused(false);
    }

    mc_result Output::SetVolume(double value) {
        if (!std::isfinite(value) || value < 0.0 || value > 1.0) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        this->volume.store(value);
        std::unique_lock ordinary(this->ordinary, std::try_to_lock);
        if (!ordinary.owns_lock()) {
            return MC_ERROR_IN_FLIGHT;
        }
        std::unique_lock lifecycle(this->lifecycle, std::try_to_lock);
        return lifecycle.owns_lock() ? this->ApplyVolume() : MC_ERROR_IN_FLIGHT;
    }

    mc_result Output::ApplyVolume() {
        const auto value = this->volume.load();
        if (this->deviceVolume == value) {
            return MC_OK;
        }
        if (!this->prepared.load()) {
            return MC_OK;
        }
        const auto result = this->factory.Invoke([&](const auto&) {
            return this->api->set_volume(this->instance, value);
        });
        if (result == MC_OK) {
            this->deviceVolume = value;
        }
        return result;
    }

    double Output::GetVolume() const {
        return this->volume.load();
    }

    mc_result Output::EnsureInstance() {
        if (this->instance) {
            return MC_OK;
        }
        const auto result = this->factory.Invoke([&](const auto& factory) {
            this->api = factory.instance_api;
            return factory.create(factory.context, &this->services, &this->instance, nullptr);
        });
        if (this->instance) {
            activeInstances.fetch_add(1);
        }
        if (result != MC_OK) {
            this->StopBackend();
            if (this->instance) {
                this->factory.Invoke([&](const auto&) {
                    this->api->destroy(this->instance);
                    return MC_OK;
                });
                activeInstances.fetch_sub(1);
                this->instance = nullptr;
            }
            return result;
        }
        musik::contract::Assert(this->instance != nullptr, "output factory succeeded without an instance");
        return MC_OK;
    }

    mc_result Output::Prepare(const mc_pcm_view& pcm, const std::atomic_bool& revoked) {
        /* the next track may need a different sample rate or larger buffers.
        keep the current setup when it fits, so gapless playback stays seamless;
        otherwise finish the queued audio before replacing that setup. */
        if (this->prepared.load() && this->format.sample_rate == pcm.format.sample_rate &&
            this->format.channels == pcm.format.channels && pcm.frame_count <= this->capacity)
        {
            return MC_OK;
        }

        /* capacity arithmetic belongs to setup, not every queued block. */
        if (pcm.frame_count > std::numeric_limits<size_t>::max() / QueueBufferCount) {
            return MC_ERROR_INVALID_ARGUMENT;
        }

        if (this->prepared.load()) {
            const auto result = this->factory.Invoke([&](const auto&) {
                return this->api->drain(this->instance, nullptr);
            });
            if (result != MC_OK) {
                return result;
            }
        }

        /* taking this lock before drain would prevent Stop from interrupting
        the wait. shutdown may have happened while we were waiting. */
        std::lock_guard lifecycle(this->lifecycle);
        if (this->stopped.load() || revoked.load()) {
            return MC_ERROR_CANCELLED;
        }

        const auto created = this->EnsureInstance();
        if (created != MC_OK) {
            return created;
        }

        /* reuse the plugin object, but release its old device resources before
        asking it to open a different audio setup. */
        this->StopBackend();

        mc_output_options options = MC_OUTPUT_OPTIONS_DEFAULT;
        options.format = pcm.format;
        options.device_id = this->PlaybackDeviceId().c_str();
        options.initial_volume = this->volume.load();
        this->capacity = std::max<size_t>(pcm.frame_count * QueueBufferCount, MinimumQueueFrames);
        options.queue_capacity_frames = this->capacity;
        const mc_output_callbacks callbacks {
            .struct_size = sizeof(mc_output_callbacks),
            .context = this,
            .completed = Completed,
            .ready = Ready,
        };
        const auto result = this->factory.Invoke([&](const auto&) {
            return this->api->prepare(this->instance, &options, &callbacks, nullptr);
        });

        if (result != MC_OK) {
            const char* reason = "output error";
            switch (result) {
                case MC_ERROR_BUSY: reason = "device busy"; break;
                case MC_ERROR_UNSUPPORTED: reason = "unsupported format"; break;
                case MC_ERROR_PLUGIN: reason = "plugin rejected preparation"; break;
                default: break;
            }
            const auto* host = this->services.host;
            if (result != MC_ERROR_CANCELLED && host && host->log) {
                const auto message = this->name + " could not open " +
                    std::to_string(options.format.sample_rate) + " Hz, " +
                    std::to_string(options.format.channels) + " channels (" + reason + ", " +
                    std::to_string(result) + ")";
                host->log(host->host_context, MC_LOG_ERROR, text("Output"), text(message));
            }
            /* prepare can open the device before a later step fails. close
            anything it opened rather than leaving it running after an error. */
            this->StopBackend();
            return result;
        }

        this->deviceVolume = options.initial_volume;
        this->format = pcm.format;
        this->prepared.store(true);
        return MC_OK;
    }

    mc_result Output::Writer::TryQueueAudioBuffer(Buffer& buffer) {
        return this->TryQueueAudioBuffer(buffer, {});
    }

    mc_result Output::Writer::TryQueueAudioBuffer(Buffer& buffer, const std::function<bool()>& stillSelected) {
        mc_pcm_view pcm = MC_PCM_VIEW_DEFAULT;
        const auto valid = readPcmView(buffer, pcm);
        if (valid != MC_OK) {
            return valid;
        }

        if (output.waitingControls.load()) {
            return MC_ERROR_QUEUE_FULL;
        }
        std::lock_guard ordinary(output.ordinary);
        /* replacement flushes take ordinary too. discard a retired source
        if the device changed hands while this write waited to enter. */
        const auto cancelled = [&] {
            return output.stopped.load() || this->revoked.load() || (stillSelected && !stillSelected());
        };
        if (cancelled()) {
            return MC_ERROR_CANCELLED;
        }
        if (output.paused) {
            return MC_ERROR_QUEUE_FULL;
        }
        const auto ready = output.Prepare(pcm, this->revoked);
        if (ready != MC_OK) {
            return ready;
        }
        /* a volume request can arrive during a blocked write. apply the most
        recent setting before sending more audio. */
        if (output.volume.load() != output.deviceVolume) {
            std::lock_guard lifecycle(output.lifecycle);
            const auto gain = output.ApplyVolume();
            if (gain != MC_OK) {
                return gain;
            }
        }
        /* opening a device can block long enough for the source to retire. */
        if (cancelled()) {
            return MC_ERROR_CANCELLED;
        }
        for (size_t i = 0; i < output.completions.size(); ++i) {
            auto& completion = output.completions[i];
            if (completion.token.load(std::memory_order_acquire) != Completion::Empty) {
                continue;
            }
            musik::contract::Assert(
                output.nextToken < UINT64_MAX / CompletionCapacity, "output token identity exhausted");
            const auto token = output.nextToken++ * CompletionCapacity + i;
            completion.buffer = &buffer;
            completion.bufferPosition = {};
            completion.token.store(token, std::memory_order_release);
            const mc_output_buffer block {
                .struct_size = sizeof(mc_output_buffer),
                .token = token,
                .pcm = pcm,
            };
            const auto result = output.factory.Invoke([&](const auto&) {
                return output.api->queue_audio_buffer(output.instance, &block);
            });
            if (result == MC_OK) {
                const auto tail = (this->firstPending + this->pendingCount) % CompletionCapacity;
                this->pendingSlots[tail] = static_cast<uint8_t>(i);
                ++this->pendingCount;
                std::lock_guard lifecycle(output.lifecycle);
                if (!output.stopped.load() && output.prepared.load()) {
                    completion.bufferPosition =
                        this->trackPosition.RecordQueuedBuffer(output.playbackPosition, pcm, buffer.Position());
                    output.visualization.Enqueue(pcm, completion.bufferPosition.FirstFrame());
                }
            }
            else {
                auto pending = token;
                const bool unclaimed = completion.token.compare_exchange_strong(pending, Completion::Empty);
                musik::contract::Assert(unclaimed, "output completed a buffer whose admission failed");
            }
            return result;
        }
        return MC_ERROR_QUEUE_FULL;
    }

    std::optional<uint64_t> Output::ReadAudibleFrame() {
        if (!this->prepared.load() || this->stopped.load()) {
            return std::nullopt;
        }
        mc_output_timing timing = MC_OUTPUT_TIMING_DEFAULT;
        const auto result = this->ReadTiming(timing);
        return this->playbackPosition.UpdateAudibleFrame(result, timing);
    }

    mc_result Output::ReadTiming(mc_output_timing& timing) {
        return this->factory.Invoke([&](const auto&) {
            return this->api->get_timing(this->instance, &timing);
        });
    }

    void MC_CALL Output::Completed(void* state, uint64_t token, mc_result outcome) noexcept {
        auto& output = *static_cast<Output*>(state);
        auto& completion = output.completions[token % CompletionCapacity];
        /* claim this exact submission before touching its result. an old
        callback must never return storage that a later track is using. */
        musik::contract::Assert(token >= CompletionCapacity, "invalid output completion token");
        const bool claimed = completion.token.compare_exchange_strong(token, Completion::Returning);
        musik::contract::Assert(claimed, "output returned an unknown or already completed buffer");
        completion.outcome = outcome;
        completion.token.store(Completion::Returned, std::memory_order_release);
        if (outcome != MC_OK && outcome != MC_ERROR_CANCELLED) {
            output.completionFailures.fetch_add(1);
        }
        output.NotifyWriters();
    }

    void MC_CALL Output::Ready(void* state) noexcept {
        static_cast<Output*>(state)->NotifyWriters();
    }

    void Output::NotifyWriters() noexcept {
        this->wakeCount.fetch_add(1);
        this->wakeCount.notify_all();
    }

} } }
