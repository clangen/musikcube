#include "PcmCapture.h"
#include <musikcore/abi.h>

#include <musikcore/plugin/stream.h>
#include <musikcore/plugin/output.hpp>
#include <musikcore/plugin/visualizer.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <asio/ip/tcp.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
    using namespace playback_fixture;

    constexpr size_t framesPerBlock = 240;
    constexpr std::size_t queueCapacity = 4;

    /* Read the host process environment. The test may enable a fault after loading this DLL. */
    bool environmentFlag(const char* name) {
#ifdef _WIN32
        return GetEnvironmentVariableA(name, nullptr, 0) != 0;
#else
        return std::getenv(name) != nullptr;
#endif
    }

    struct Channel;

    /* retain C PCM and its token until the capture worker consumes it.
    completion publishes ownership; player work runs on its own worker. */
    struct PendingBuffer {
        mc_pcm_view pcm;
        mc_output_callbacks callbacks;
        uint64_t token;
        Channel* owner;
        size_t offset {};
    };

    struct Channel {
        std::deque<PendingBuffer> buffers;
        double gain { 1.0 };
        bool playing {};
        bool started {};
        bool stopped { true };
        size_t callbacksInFlight {};
        size_t admitted {};
        bool waitingForSpace {};
    };

    class Capture {
    public:
        Capture() : worker([this](std::stop_token stop) { this->Consume(stop); }) {}
        ~Capture() {
            {
                std::lock_guard lock(this->mutex);
                this->worker.request_stop();
            }
            this->changed.notify_all();
        }

        std::size_t Read(CapturedFrame* destination, std::size_t capacity) {
            std::lock_guard lock(this->mutex);
            if (destination) {
                std::copy_n(this->frames.begin(), std::min(capacity, this->frames.size()), destination);
            }
            return this->frameCount;
        }

        void StoreFrames(bool enabled) {
            std::lock_guard lock(this->mutex);
            this->storeFrames = enabled;
        }

        std::size_t AudibleFrames() {
            std::lock_guard lock(this->mutex);
            return this->audibleFrames;
        }

        void SetCaptureWindow(size_t queued, FramePredicate holdAt) {
            std::lock_guard lock(this->mutex);
            this->reserve = queued;
            this->holdAt = holdAt;
            this->changed.notify_all();
        }

        void HoldCompletionUnlocked(bool hold) {
            this->holdCompletion = hold;
            this->changed.notify_all();
        }

        void HoldCompletion(bool hold) {
            std::lock_guard lock(this->mutex);
            this->HoldCompletionUnlocked(hold);
        }

        /* inject only the device control selected by the current test. */
        void SetControlFailure(ControlFailure failure) {
            std::lock_guard lock(this->mutex);
            this->controlFailure = failure;

        }

        bool Wait(CaptureEvent event, Observation observation) {
            std::unique_lock lock(this->mutex);
            const auto observed = [&] {
                switch (event) {
                    case CaptureEvent::FirstFrame: return this->frameCount > 0;
                    case CaptureEvent::Preparing: return this->preparing;
                    case CaptureEvent::Draining: return this->draining;
                    case CaptureEvent::HeldCompletion: return this->heldCompletion;
                    case CaptureEvent::Stop: return this->stopObserved;
                    case CaptureEvent::Resumed: return this->stopObserved && this->frameCount > this->framesAtStop;
                    case CaptureEvent::Balanced: return this->submitted == this->returned;
                    case CaptureEvent::Overlap: return this->overlap;
                    case CaptureEvent::SourceOpening: return this->sourceOpening;
                    case CaptureEvent::HeldSourceInterrupt:
                        return this->heldSourceInterrupt;
                    case CaptureEvent::SourceInterrupted: return this->sourceInterrupted;
                    case CaptureEvent::SecondPrepared: return this->secondPrepared;
                    case CaptureEvent::HeldRetiredQueue: return this->heldRetiredQueue;
                    case CaptureEvent::SourceReleased: return this->sourceReleased;
                    case CaptureEvent::OnlyOneOutputPaused:
                        return std::ranges::count_if(this->channels, [](const Channel* channel) {
                            return !channel->stopped;
                        }) == 1 && std::ranges::none_of(this->channels, [](const Channel* channel) {
                            return channel->playing && !channel->stopped;
                        });

                }
                return false;
            };
            if (observation == Observation::Current) {
                return observed();
            }
            this->changed.wait(lock, observed);
            return true;
        }

        ControlFailure controlFailure = ControlFailure::None;

        mc_result GateSourceOpen() {
            std::unique_lock lock(this->mutex);
            this->sourceOpening = true;
            this->changed.notify_all();
            this->changed.wait(lock, [&] {
                return this->releaseSource || this->sourceInterrupted || this->seekPending;
            });
            if (this->sourceInterrupted) {
                return MC_ERROR_CANCELLED;
            }
            return this->seekPending ? MC_ERROR_BUSY : MC_ERROR_IO;
        }

        void SetSeekPending(bool pending) {
            std::lock_guard lock(this->mutex);
            this->seekPending = pending;
            this->changed.notify_all();
        }

        void ReleaseSourceOpen() {
            std::lock_guard lock(this->mutex);
            this->releaseSource = true;
            this->changed.notify_all();
        }

        void HoldSourceInterrupt(bool hold) {
            std::lock_guard lock(this->mutex);
            this->holdSourceInterrupt = hold;
            this->changed.notify_all();
        }

        void InterruptSource() {
            std::unique_lock lock(this->mutex);
            if (this->holdSourceInterrupt) {
                this->heldSourceInterrupt = true;
                this->changed.notify_all();
                this->changed.wait(lock, [&] {
                    return !this->holdSourceInterrupt;
                });
                this->heldSourceInterrupt = false;
            }
            this->sourceInterrupted = true;
            this->changed.notify_all();
        }

        void GateRetiredQueue() {
            std::lock_guard lock(this->mutex);
            this->gateRetiredQueue = true;
        }

        void ReleaseSource() {
            std::lock_guard lock(this->mutex);
            this->sourceReleased = true;
            this->changed.notify_all();
        }

        bool WaitFrames(std::size_t frames) {
            std::unique_lock lock(this->mutex);
            this->changed.wait(lock,
                [&] { return this->frameCount >= frames; });
            return true;
        }

        bool WaitSignal(std::size_t cursor, FramePredicate matches) {
            std::unique_lock lock(this->mutex);
            this->changed.wait(lock, [&] {
                while (cursor < this->frames.size()) {
                    if (matches(this->frames[cursor++])) {
                        return true;
                    }
                }
                return false;
            });
            return true;
        }

        bool WaitAudibleFrames(std::size_t frames) {
            std::unique_lock lock(this->mutex);
            this->changed.wait(lock,
                [&] { return this->audibleFrames >= frames; });
            return true;
        }

        void MarkStopped(bool started) {
            this->stopObserved |= started;
            this->interrupted |= started;
            this->framesAtStop = this->frameCount;
        }

        mc_result Return(const PendingBuffer& pending) {
            mc_result outcome;
            {
                std::lock_guard lock(this->mutex);
                outcome = pending.owner->stopped ? MC_ERROR_CANCELLED : MC_OK;
                if (outcome == MC_OK && this->failCompletion) {
                    outcome = MC_ERROR_IO;
                }
            }
            if (outcome == MC_OK && environmentFlag("MUSIKCORE_TEST_OUTPUT_COMPLETION_ERROR")) {
                outcome = MC_ERROR_IO;
            }
            pending.callbacks.completed(pending.callbacks.context, pending.token, outcome);
            if (pending.callbacks.ready) {
                pending.callbacks.ready(pending.callbacks.context);
            }
            std::lock_guard lock(this->mutex);
            --pending.owner->callbacksInFlight;
            ++this->returned;
            this->changed.notify_all();
            return outcome;
        }

        std::size_t Outstanding() {
            std::lock_guard lock(this->mutex);
            return this->submitted - this->returned;
        }

        std::mutex mutex;
        std::condition_variable changed;
        std::vector<Channel*> channels;
        bool interrupted {};
        bool stopObserved {};
        bool holdFlush {};
        bool flushing {};
        std::size_t submitted {};
        bool deferCompletion {};
        bool failCompletion {};
        bool secondPrepared {};
        bool holdPrepare {};
        bool preparing {};
        bool draining {};
        bool gateRetiredQueue {};
        bool heldRetiredQueue {};
        bool sourceReleased {};

    private:
        bool DeferredCompletionReady() const {
            return this->deferredCompletion &&
                (this->failCompletion || this->deferredCompletion->owner->stopped);
        }

        /* the UI driver owns this device clock. one completed block is enough
        to start playback; leave subsequent blocks queued for pause and stop. */
        void PlayFirstBuffer(std::stop_token stop, const char* gate) {
            std::unique_lock lock(this->mutex);
            const auto playable = [&] {
                return std::ranges::find_if(this->channels, [](const Channel* channel) {
                    return channel->playing && channel->waitingForSpace && !channel->buffers.empty();
                });
            };
            this->changed.wait(lock, [&] { return stop.stop_requested() || playable() != this->channels.end(); });
            if (stop.stop_requested()) {
                return;
            }
            lock.unlock();

            asio::io_context io;
            asio::ip::tcp::socket socket(io);
            const auto port = static_cast<unsigned short>(std::stoi(gate));
            char release = 0;
            socket.async_connect({ asio::ip::address_v4::loopback(), port }, [&](auto error) {
                if (!error) {
                    asio::async_read(socket, asio::buffer(&release, 1), [](auto, auto) {});
                }
            });
            std::stop_callback cancel(stop, [&] { io.stop(); });
            io.run();
            if (release != '1') {
                if (!stop.stop_requested()) {
                    std::fputs("UI output: could not obtain driver release\n", stderr);
                }
                return;
            }

            lock.lock();
            const auto channel = playable();
            if (channel == this->channels.end()) {
                std::fputs("UI output: queued PCM disappeared before release\n", stderr);
                return;
            }
            auto pending = (*channel)->buffers.front();
            (*channel)->buffers.pop_front();
            ++(*channel)->callbacksInFlight;
            lock.unlock();

            const auto outcome = this->Return(pending);
            if (outcome != MC_OK) {
                release = outcome == MC_ERROR_CANCELLED ? 'C' : 'E';
                std::fprintf(stderr, "UI output: first token %llu completed with status %d\n",
                    static_cast<unsigned long long>(pending.token), static_cast<int>(outcome));
            }
            asio::error_code error;
            asio::write(socket, asio::buffer(&release, 1), error);
            if (error) {
                std::fprintf(stderr, "UI output: acknowledgment failed (%s)\n", error.message().c_str());
            }
        }

        void Consume(std::stop_token stop) {
            if (const auto* gate = std::getenv("MUSIKCORE_TEST_TRANSPORT_GATE")) {
                this->PlayFirstBuffer(stop, gate);
                return;
            }
            std::unique_lock lock(this->mutex);
            while (!stop.stop_requested()) {
                this->changed.wait(lock, [&] {
                    return stop.stop_requested() || this->DeferredCompletionReady() || std::ranges::any_of(this->channels,
                        [this](const auto* channel) {
                            return channel->playing && channel->buffers.size() > this->reserve;
                        });
                });
                if (stop.stop_requested()) {
                    break;
                }

                this->ConsumeBlock(lock, stop);
            }
        }

        void ConsumeBlock(std::unique_lock<std::mutex>& lock, std::stop_token stop) {
            std::array<CapturedFrame, framesPerBlock> mixed {};
            std::vector<PendingBuffer> complete;
            if (this->DeferredCompletionReady()) {
                complete.push_back(*this->deferredCompletion);
                this->deferredCompletion.reset();
            }
            std::size_t framesWritten = 0;

            /* mix queued outputs into the same captured block. */
            for (auto* channel : this->channels) {
                if (!channel->playing) {
                    continue;
                }
                if (!channel->started) {
                    if (channel->buffers.empty()) {
                        continue;
                    }
                    channel->started = true;
                }

                std::size_t i = 0;
                while (i != mixed.size() && channel->buffers.size() > this->reserve) {
                    auto& pending = channel->buffers.front();
                    const auto count = pending.pcm.format.channels;
                    const auto* input = pending.pcm.data;
                    auto& frame = mixed[i++];
                    const auto gain = static_cast<float>(channel->gain);

                    frame.left += gain * input[pending.offset];
                    frame.right += gain * input[pending.offset + count - 1];
                    pending.offset += count;
                    if (pending.offset == pending.pcm.frame_count * count) {
                        ++channel->callbacksInFlight;
                        /* keep one token for fault injection even if the
                        device catches up before the test signals failure. */
                        if (this->deferCompletion && !this->failCompletion) {
                            if (this->deferredCompletion) {
                                complete.push_back(*this->deferredCompletion);
                            }
                            this->deferredCompletion = pending;
                        }
                        else {
                            complete.push_back(pending);
                        }
                        channel->buffers.pop_front();
                    }
                }
                framesWritten = std::max(i, framesWritten);
            }

            if (framesWritten) {
                mixed.front().interrupted = std::exchange(this->interrupted, false);
                this->frameCount += framesWritten;
                this->audibleFrames += framesWritten;
                if (!this->overlap) {
                    this->overlap = std::ranges::any_of(mixed,
                        [](const auto& frame) { return frame.left > 0.01f && frame.right > 0.01f; });
                }
                if (this->holdAt && std::any_of(mixed.begin(), mixed.begin() + framesWritten, this->holdAt)) {
                    this->reserve = queueCapacity;
                    this->holdAt = nullptr;
                }
                if (this->storeFrames) {
                    this->frames.insert(this->frames.end(), mixed.begin(), mixed.begin() + framesWritten);
                }
            }

            /* A completion callback can synchronously start or stop another output. */
            this->changed.notify_all();
            if (!complete.empty() && this->holdCompletion) {
                this->heldCompletion = true;
                this->changed.notify_all();
                this->changed.wait(lock, [&] { return !this->holdCompletion || stop.stop_requested(); });
                this->heldCompletion = false;
            }
            lock.unlock();
            for (const auto& pending : complete) {
                this->Return(pending);
            }
            lock.lock();
        }

        std::vector<CapturedFrame> frames;
        std::optional<PendingBuffer> deferredCompletion;
        std::size_t framesAtStop {};
        std::size_t frameCount {};
        std::size_t audibleFrames {};
        std::size_t returned {};
        bool storeFrames { true };
        size_t reserve {};
        FramePredicate holdAt {};
        bool overlap {};
        bool sourceOpening {};
        bool releaseSource {};
        bool holdSourceInterrupt {};
        bool heldSourceInterrupt {};
        bool sourceInterrupted {};
        bool seekPending {};
        bool holdCompletion {};
        bool heldCompletion {};
        std::jthread worker;
    };

    Capture& capture() {
        static Capture capture;
        return capture;
    }

    /* the URI chooses whether the source blocks on open, read or seek. */
    struct GatedSource {
        bool playing = false;
        bool holdSeek = false;
        bool readAhead = false;
        size_t frames = 0;
    };

    const mc_stream_vtable gatedMethods {
        .struct_size = sizeof(mc_stream_vtable),
        .destroy =
            [](void* instance) {
                delete static_cast<GatedSource*>(instance);
                capture().ReleaseSource();
            },
        .open = [](void* instance, const char* uri, mc_stream_open_flags, mc_error**) -> mc_result {
            const std::string_view path(uri);
            auto& source = *static_cast<GatedSource*>(instance);
            source.holdSeek = path == stalledDuringSeek;
            source.readAhead = path == readAheadSource;
            source.playing = source.holdSeek || source.readAhead ||
                path == stalledDuringPlayback || path == failedDuringPlayback;
            if (source.playing || path == stalledDecoderInput) {
                std::lock_guard lock(capture().mutex);
                capture().deferCompletion = path == failedDuringPlayback;
                return MC_OK;
            }
            capture().GateSourceOpen();
            return MC_ERROR_CANCELLED;
        },
        .close = [](void*) -> mc_result {
            return MC_OK;
        },
        .interrupt =
            [](void*) {
                capture().InterruptSource();
            },
        .get_info = [](void* instance, mc_stream_info* info) -> mc_result {
            *info = MC_STREAM_INFO_DEFAULT;
            info->flags = MC_STREAM_READABLE | MC_STREAM_LENGTH_KNOWN;
            const auto& source = *static_cast<GatedSource*>(instance);
            const bool playing = source.playing;
            if (source.holdSeek || source.readAhead) {
                info->flags |= MC_STREAM_SEEKABLE;
            }
            if (playing) {
                info->flags |= MC_STREAM_CAN_PREFETCH;
            }
            info->length_bytes = playing ? 20 * sampleRate : 4;
            info->uri = { stalledDecoderInput, sizeof(stalledDecoderInput) - 1 };
            info->extension = { "bytes", 5 };
            return MC_OK;
        },
        .read = [](void* instance, void* data, size_t size, size_t* count, mc_read_state* state,
                    mc_error**) -> mc_result {
            auto& source = *static_cast<GatedSource*>(instance);
            if (source.readAhead) {
                if (source.frames == blockedReadFrame) {
                    *count = 0;
                    return capture().GateSourceOpen();
                }
                if (source.frames < blockedReadFrame) {
                    size = std::min(size, blockedReadFrame - source.frames);
                }
                for (size_t i = 0; i < size; ++i) {
                    static_cast<unsigned char*>(data)[i] = readAheadByte(source.frames++);
                }
                *count = size;
                *state = MC_READ_MORE;
                return MC_OK;
            }
            if (source.holdSeek || (source.playing && source.frames < 2 * sampleRate)) {
                std::fill_n(static_cast<unsigned char*>(data), size, 64);
                source.frames += size;
                *count = size;
                *state = MC_READ_MORE;
                return MC_OK;
            }
            *count = 0;
            capture().GateSourceOpen();
            return MC_ERROR_CANCELLED;
        },
        .write = [](void*, const void*, size_t, size_t*, mc_error**) -> mc_result {
            return MC_ERROR_UNSUPPORTED;
        },
        .seek = [](void* instance, uint64_t frame, mc_error**) -> mc_result {
            auto& source = *static_cast<GatedSource*>(instance);
            if (source.readAhead) {
                source.frames = static_cast<size_t>(frame);
                return MC_OK;
            }
            if (!source.holdSeek) {
                return MC_ERROR_UNSUPPORTED;
            }
            capture().GateSourceOpen();
            return MC_ERROR_CANCELLED;
        },
        .tell = [](void*, uint64_t*) -> mc_result {
            return MC_ERROR_UNSUPPORTED;
        },
        .set_seek_pending =
            [](void* instance, uint32_t pending) {
                if (static_cast<GatedSource*>(instance)->readAhead) {
                    capture().SetSeekPending(pending != 0);
                }
            },
    };

    const mc_stream_factory gatedFactory {
        .struct_size = sizeof(mc_stream_factory),
        .context = nullptr,
        .instance_api = &gatedMethods,
        .can_handle = [](void*, const mc_media_hint* hint, uint32_t* supported) -> mc_result {
            const std::string_view uri(hint->uri.data, hint->uri.length);
            *supported = uri == stalledSource || uri == stalledDecoderInput ||
                uri == stalledDuringSeek || uri == stalledDuringPlayback || uri == failedDuringPlayback ||
                uri == readAheadSource;
            return MC_OK;
        },
        .create = [](void*, const mc_plugin_services*, void** instance, mc_error**) -> mc_result {
            *instance = new GatedSource();
            return environmentFlag("MUSIKCORE_TEST_EXPECT_ABORT") ? MC_ERROR_IO : MC_OK;
        },
    };

    class CaptureOutput final {
    public:
        CaptureOutput() {
            auto& sink = capture();
            std::lock_guard lock(sink.mutex);
            sink.channels.push_back(&this->channel);
        }

        ~CaptureOutput() {
            auto& sink = capture();
            std::lock_guard lock(sink.mutex);
            std::erase(sink.channels, &this->channel);
        }

        mc_result Prepare(const mc_output_options& options, const mc_output_callbacks& callbacks) {
            this->callbacks = callbacks;
            this->channel.stopped = false;
            this->channel.admitted = 0;
            this->channel.waitingForSpace = false;
            this->SetVolume(options.initial_volume);
            const auto result = this->Resume();
            auto& sink = capture();
            std::unique_lock lock(sink.mutex);
            if (sink.holdPrepare) {
                sink.preparing = true;
                sink.changed.notify_all();
                sink.changed.wait(lock, [&] { return !sink.holdPrepare; });
            }
            if (sink.channels.size() > 1 && sink.channels.front() != &this->channel) {
                sink.secondPrepared = true;
                sink.changed.notify_all();
            }
            return result;
        }

        mc_result Pause() {
            auto& sink = capture();
            std::lock_guard lock(sink.mutex);
            /* in the TUI test, reject the first pause once. keep the device
            busy on the next pause so the user must see the failure. */
            if (environmentFlag("MUSIKCORE_TEST_TRANSPORT_GATE") && ++this->pauseAttempts != 2) {
                return MC_ERROR_IN_FLIGHT;
            }
            if (sink.controlFailure == ControlFailure::Pause) {
                return MC_ERROR_IO;
            }
            this->channel.playing = false;
            this->busyResume = environmentFlag("MUSIKCORE_TEST_TRANSPORT_GATE");
            return MC_OK;
        }

        mc_result Resume() {
            auto& sink = capture();
            std::lock_guard lock(sink.mutex);
            if (this->busyResume) {
                this->busyResume = false;
                return MC_ERROR_IN_FLIGHT;
            }
            if (sink.controlFailure == ControlFailure::Resume) {
                return MC_ERROR_IO;
            }
            this->channel.playing = true;
            sink.changed.notify_all();
            return MC_OK;
        }

        mc_result SetVolume(double volume) {
            std::lock_guard lock(capture().mutex);
            this->channel.gain = volume;
            return MC_OK;
        }

        double GetVolume() const {
            std::lock_guard lock(capture().mutex);
            return this->channel.gain;
        }

        mc_result Stop() noexcept {
            auto& sink = capture();
            std::deque<PendingBuffer> discarded;
            {
                std::lock_guard lock(sink.mutex);
                sink.MarkStopped(this->channel.started);
                this->channel.playing = false;
                this->channel.started = false;
                this->channel.stopped = true;
                discarded.swap(this->channel.buffers);
                this->channel.callbacksInFlight += discarded.size();
                /* Stop must interrupt the fixture's held completion gate too;
                no callback may outlive this instance. */
                if (this->channel.callbacksInFlight) {
                    sink.HoldCompletionUnlocked(false);
                }
                sink.changed.notify_all();
            }
            for (const auto& pending : discarded) {
                sink.Return(pending);
            }
            std::unique_lock lock(sink.mutex);
            sink.changed.wait(lock, [&] { return !this->channel.callbacksInFlight; });
            return MC_OK;
        }

        mc_result QueueAudioBuffer(const mc_output_buffer& block) noexcept {
            if (block.pcm.format.sample_rate != sampleRate || block.pcm.format.channels > 2) {
                return MC_ERROR_UNSUPPORTED;
            }
            auto& sink = capture();
            std::unique_lock lock(sink.mutex);
            if (sink.gateRetiredQueue && sink.channels.front() == &this->channel) {
                /* hold the shared device write until shutdown interrupts it. */
                sink.heldRetiredQueue = true;
                sink.changed.notify_all();
                sink.changed.wait(lock, [&] { return this->channel.stopped; });
            }
            if (this->channel.stopped) {
                return MC_ERROR_CANCELLED;
            }
            if (this->channel.admitted && environmentFlag("MUSIKCORE_TEST_OUTPUT_QUEUE_ERROR")) {
                return MC_ERROR_IO;
            }
            /* In the transport UI test the device plays one block and then
               stalls. Wait for the next write to hit backpressure before
               releasing the first block, so the test controls that ordering. */
            if (this->channel.admitted && environmentFlag("MUSIKCORE_TEST_TRANSPORT_GATE")) {
                this->channel.waitingForSpace = true;
                sink.changed.notify_all();
                return MC_ERROR_QUEUE_FULL;
            }
            if (this->channel.buffers.size() == queueCapacity) {
                return MC_ERROR_QUEUE_FULL;
            }
            this->channel.buffers.push_back({ block.pcm, this->callbacks, block.token, &this->channel });
            ++sink.submitted;
            ++this->channel.admitted;
            sink.changed.notify_all();
            return MC_OK;
        }

        mc_result Flush() {
            auto& sink = capture();
            std::unique_lock lock(sink.mutex);
            if (sink.holdFlush) {
                sink.flushing = true;
                sink.changed.notify_all();
                sink.changed.wait(lock, [&] { return !sink.holdFlush; });
                sink.flushing = false;
            }
            return MC_ERROR_UNSUPPORTED;
        }
        mc_result Drain() {
            auto& sink = capture();
            std::unique_lock lock(sink.mutex);
            sink.draining = true;
            sink.changed.notify_all();
            if (!this->channel.playing && !this->channel.buffers.empty()) {
                return MC_ERROR_IN_FLIGHT;
            }
            sink.changed.wait(lock, [&] {
                return this->channel.stopped || (this->channel.buffers.empty() && !this->channel.callbacksInFlight);
            });
            return this->channel.stopped ? MC_ERROR_CANCELLED : MC_OK;
        }

        static mc_result VisitDevices(mc_output_device_fn, void*) { return MC_OK; }
        static mc_result ReadDefaultDevice(mc_output_device_fn, void*) { return MC_ERROR_NOT_FOUND; }
        mc_result GetDefaultFormat(mc_string_view, mc_audio_format& format) {
            format = {
                .sample_rate = sampleRate,
                .channels = 2,
                .channel_layout = 0,
            };
            return MC_OK;
        }

    private:
        Channel channel;
        unsigned pauseAttempts = 0;
        bool busyResume = false;
        mc_output_callbacks callbacks = MC_OUTPUT_CALLBACKS_DEFAULT;
    };

    std::atomic<bool> spectrumDelivered { false };

    class CaptureVisualizer {
    public:
        static constexpr mc_visualizer_inputs Inputs = MC_VISUALIZER_INPUT_SPECTRUM;

        explicit CaptureVisualizer(const mc_plugin_services&) {}

        static const char* Name() { return "Capture spectrum"; }

        mc_result Show() {
            spectrumDelivered.store(false);
            this->visible.store(true);
            return MC_OK;
        }

        mc_result Hide() {
            this->visible.store(false);
            return MC_OK;
        }

        mc_result IsVisible(bool& value) const {
            value = this->visible.load();
            return MC_OK;
        }

        mc_result WriteSpectrum(const float*, size_t, uint32_t) {
            spectrumDelivered.store(true);
            spectrumDelivered.notify_all();
            return MC_OK;
        }

    private:
        std::atomic<bool> visible { false };
    };

    mc_result MC_CALL initialize(const mc_plugin_host* host, void** state, mc_error**) {
        *state = nullptr;
        const mc_plugin_capability capability {
            .struct_size = sizeof(mc_plugin_capability),
            .id = MC_PLUGIN_CAPABILITY_STREAM,
            .api = &gatedFactory,
            .api_size = sizeof(gatedFactory),
        };
        const auto registered = host->register_plugin_capability(host->host_context, &capability);
        if (registered != MC_OK) {
            return registered;
        }
        const auto status = musik::core::plugin::RegisterVisualizer<CaptureVisualizer>(*host);
        return status == MC_OK ? musik::core::plugin::RegisterOutput<CaptureOutput>(*host) : status;
    }
    void MC_CALL shutdown(void*) {}
}

extern "C" MC_PLUGIN_API mc_result MC_CALL mc_plugin_get_api(
    uint32_t version, const mc_plugin_host* host, mc_plugin_api* plugin, mc_error** error)
{
    const auto result = mc_plugin_host_validate(version, host, plugin, error);
    if (result != MC_OK) {
        return result;
    }
    *plugin = MC_PLUGIN_API_DEFAULT;
    plugin->id = "capture.output";
    plugin->name = driver;
    plugin->initialize = initialize;
    plugin->shutdown = shutdown;
    return MC_OK;
}

extern "C" MC_PLUGIN_API void ReleasePcmSourceOpen() {
    capture().ReleaseSourceOpen();
}

extern "C" MC_PLUGIN_API void HoldPcmSourceInterrupt(bool hold) {
    capture().HoldSourceInterrupt(hold);
}

extern "C" MC_PLUGIN_API void SetPcmControlFailure(ControlFailure failure) {
    capture().SetControlFailure(failure);
}

extern "C" MC_PLUGIN_API void FailPcmCompletion() {
    auto& sink = capture();
    std::lock_guard lock(sink.mutex);
    sink.failCompletion = true;
    sink.changed.notify_all();
}

extern "C" MC_PLUGIN_API void GateRetiredPcmQueue() {
    capture().GateRetiredQueue();
}

extern "C" MC_PLUGIN_API std::size_t ReadPcmCapture(CapturedFrame* destination, std::size_t capacity) {
    return capture().Read(destination, capacity);
}

extern "C" MC_PLUGIN_API void HoldPcmPrepare(bool hold) {
    auto& sink = capture();
    std::lock_guard lock(sink.mutex);
    sink.holdPrepare = hold;
    sink.changed.notify_all();
}

extern "C" MC_PLUGIN_API void HoldPcmCompletion(bool hold) {
    capture().HoldCompletion(hold);
}

extern "C" MC_PLUGIN_API bool WaitPcmCapture(CaptureEvent event, Observation observation) {
    return capture().Wait(event, observation);
}

extern "C" MC_PLUGIN_API std::size_t OutstandingPcmCapture() {
    return capture().Outstanding();
}

extern "C" MC_PLUGIN_API bool WaitPcmCaptureFrames(std::size_t frames) {
    return capture().WaitFrames(frames);
}

extern "C" MC_PLUGIN_API bool WaitPcmCaptureSignal(std::size_t start, FramePredicate matches) {
    return capture().WaitSignal(start, matches);
}

extern "C" MC_PLUGIN_API bool WaitAudiblePcmFrames(std::size_t frames) {
    return capture().WaitAudibleFrames(frames);
}

extern "C" MC_PLUGIN_API void StorePcmCapture(bool enabled) {
    capture().StoreFrames(enabled);
}

extern "C" MC_PLUGIN_API std::size_t AudiblePcmCapture() {
    return capture().AudibleFrames();
}

extern "C" MC_PLUGIN_API void SetPcmCaptureWindow(size_t queued, FramePredicate holdAt) {
    capture().SetCaptureWindow(queued, holdAt);
}

extern "C" MC_PLUGIN_API void WaitForCapturedSpectrum() {
    spectrumDelivered.wait(false);
}

extern "C" MC_PLUGIN_API void HoldPcmFlush(bool hold) {
    auto& sink = capture();
    std::lock_guard lock(sink.mutex);
    sink.holdFlush = hold;
    sink.changed.notify_all();
}

extern "C" MC_PLUGIN_API void WaitForHeldPcmFlush() {
    auto& sink = capture();
    std::unique_lock lock(sink.mutex);
    sink.changed.wait(lock, [&] { return sink.flushing; });
}
