#pragma once

#include <musikcore/abi.h>
#include <optional>

namespace musik { namespace core { namespace audio {

    class Buffer;

    /* one track writes decoded PCM here and collects its accepted buffers before teardown. */
    class Writer {
    public:
        /* the player gets each buffer back on its own worker. the outcome
        tells it whether to process the samples or just recycle the buffer. */
        struct CompletionSink {
            virtual ~CompletionSink() = default;
            virtual void CompleteBuffer(musik::core::audio::Buffer*, mc_result) = 0;
        };

        virtual ~Writer() = default;

        /* on MC_ERROR_QUEUE_FULL the worker keeps the buffer and can retry it. */
        virtual mc_result TryQueueAudioBuffer(musik::core::audio::Buffer& buffer) = 0;
        /* after MC_ERROR_QUEUE_FULL, wait for another chance to queue the
        same buffer. a seek or stop can interrupt the wait. */
        virtual void WaitForQueueSpace() noexcept = 0;

        /* deliver returned buffers to the sink. keep doing this until
        HasPending is false before destroying the writer. */
        virtual void ProcessCompletions() = 0;
        virtual bool HasPending() const noexcept = 0;

        /* return this track's audible media time in seconds, even when
        another track shares the output. return no position before its
        first queued buffer, including after a seek, or while a device
        control is busy. UI snapshots never wait for device work. */
        virtual std::optional<double> GetPosition() const = 0;

        /* when the worker needs storage back, wait before checking
        ProcessCompletions again. a playback command can also wake it. */
        virtual void WaitForReturnedBuffer() noexcept = 0;

        virtual mc_result ResetForSeek() = 0;
        virtual mc_result PrewarmOutput(const mc_audio_format& format, size_t frames) = 0;
        virtual mc_result Drain() = 0;
        virtual mc_result StopAfterFailure() = 0;
        /* the transport can call this from another thread. calls already
        in progress can finish. resuming the output never reopens this writer. */
        virtual void Revoke() noexcept = 0;

        /* wake the worker after a seek or stop command. */
        virtual void Wake() noexcept = 0;
    };

} } }
