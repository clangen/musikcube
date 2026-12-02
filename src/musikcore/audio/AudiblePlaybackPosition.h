#pragma once

#include <musikcore/detail/state-version.hpp>
#include <musikcore/common/DeleteDefaults.h>
#include <musikcore/plugin/output.h>
#include <optional>

namespace musik { namespace core { namespace audio {

    /* tracks the playback position the listener is currently hearing at the
    speakers. decoded or queued audio can be further ahead because it is still
    waiting to play.

    Output records queued and returned frames and supplies device timing.
    the device frame count continues across track changes. Output's lifecycle
    mutex guards this clock. */
    class AudiblePlaybackPosition {
    public:
        /* small metadata value kept beside an output buffer, not the buffer
        or its audio storage. it records where that buffer's frames were queued
        and which output reset they belong to. returned buffers keep this value
        so old audio recycled after a seek cannot advance the new playback. */
        class BufferPosition {
        public:
            BufferPosition() = default;

            /* VisualizationAudioQueue uses this zero-based output frame index
            to schedule its separate PCM copy at the same playback position. */
            uint64_t FirstFrame() const noexcept { return this->firstFrame; }

        private:
            friend class AudiblePlaybackPosition;
            friend class TrackPlaybackPosition;

            BufferPosition(StateVersion timelineVersion, uint64_t firstFrame, uint64_t endFrame) noexcept
            : timelineVersion(timelineVersion)
            , firstFrame(firstFrame)
            , endFrame(endFrame) {}

            StateVersion timelineVersion = {};
            uint64_t firstFrame = 0;
            uint64_t endFrame = 0;
        };

        MUSIK_DELETE_COPY_AND_MOVE(AudiblePlaybackPosition);

        AudiblePlaybackPosition() = default;

        /* record an accepted buffer's range on the device timeline. */
        BufferPosition RecordQueuedBuffer(const mc_pcm_view& pcm) noexcept;

        /* the playback worker calls this when a successfully queued buffer's
        storage returns. returned storage is reusable, not necessarily audible;
        its frame count is only an estimate when device timing is unavailable.
        ignore metadata from before `Reset()`. */
        void RecordReturnedBuffer(const BufferPosition& bufferPosition) noexcept;

        /* Output calls this after stopping/flushing the old audio, before
        queueing new audio for a seek or format change. start output frames
        back at zero and make old buffer/track positions unusable. */
        void Reset() noexcept;

        /* Output calls this with the status and reading from `get_timing()`.
        return the number of output PCM frames that should have been heard,
        after device delay. if timing is unavailable or its counter restarted,
        estimate from queued duration or returned storage instead. a busy read
        returns no value, so consumers can keep their current picture/position.
        this is the same frame count for both track position and visualization. */
        std::optional<uint64_t> UpdateAudibleFrame(mc_result status, const mc_output_timing& timing) noexcept;

        /* duration remaining between the audible frame and the last submission. */
        double QueuedSeconds(uint64_t audibleFrame) const noexcept {
            return this->sampleRate && this->submittedFrames > audibleFrame
                ? static_cast<double>(this->submittedFrames - audibleFrame) / this->sampleRate
                : 0.0;
        }

    private:
        friend class TrackPlaybackPosition;

        /* a device timeline reset invalidates frame positions captured before it. */
        StateVersion timelineVersion = StateVersion::FromValue(1);
        uint64_t submittedFrames = 0;
        uint64_t completedFrames = 0;
        uint64_t lastAudibleFrame = 0;
        uint32_t sampleRate = 0;
        /* the plugin's mc_output_timing.generation value. its counter can reset
        without an Output seek/stop, so it must be checked separately. */
        std::optional<StateVersion> deviceVersion;
        bool nativeCounterRestarted = false;
    };

    /* each writer remembers where its track starts and ends on the shared
    device timeline. a fresh value starts a new track on the same output. */
    class TrackPlaybackPosition {
    public:
        AudiblePlaybackPosition::BufferPosition RecordQueuedBuffer(
            AudiblePlaybackPosition& output, const mc_pcm_view& pcm, double mediaStart) noexcept;

        std::optional<double> GetSeconds(
            const AudiblePlaybackPosition& output, std::optional<uint64_t> audibleFrame) noexcept;

    private:
        StateVersion timelineVersion = {};
        uint64_t firstFrame = 0;
        uint64_t endFrame = 0;
        double mediaStart = 0;
        double lastKnown = 0;
    };

} } }
