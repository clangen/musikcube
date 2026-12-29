#pragma once

#include <cstddef>

namespace playback_fixture {

    inline constexpr char driver[] = "Capture";
    inline constexpr int sampleRate = 48000;
    inline constexpr char stalledSource[] = "fixture://stalled-source.wav";

    inline constexpr char stalledDecoderInput[] = "fixture://stalled-decoder.bytes";

    inline constexpr char stalledDuringSeek[] = "fixture://seek-stall.bytes";
    inline constexpr char stalledDuringPlayback[] = "fixture://playing-stall.bytes";
    inline constexpr char failedDuringPlayback[] = "fixture://playing-output-error.bytes";

    /* freeze the device after the initial pool has turned over. the next
    four seconds must be playable while the source waits for a seek or error. */
    inline constexpr char readAheadSource[] = "fixture://read-ahead.bytes";
    inline constexpr std::size_t holdOutputFrame = 6 * sampleRate;
    inline constexpr std::size_t blockedReadFrame = 10 * sampleRate;

    inline constexpr unsigned char readAheadByte(std::size_t frame) {
        return frame == holdOutputFrame ? 255 : static_cast<unsigned char>(1 + frame % 127);
    }

    struct CapturedFrame {
        float left {};
        float right {};
        bool underrun {};
        bool interrupted {};
    };

    enum class ControlFailure { None, Pause, Resume };
    using SetControlFailure = void (*)(ControlFailure);

    using ReadCapture = std::size_t (*)(CapturedFrame*, std::size_t);

    enum class CaptureEvent {
        FirstFrame, HeldCompletion, Stop, Resumed, Balanced, Overlap, SourceOpening, SourceInterrupted,
        SecondPrepared, HeldRetiredQueue, SourceReleased, OnlyOneOutputPaused, Draining, Preparing, HeldSourceInterrupt
    };
    using HoldCompletion = void (*)(bool);
    enum class Observation { Current, Await };
    using WaitCapture = bool (*)(CaptureEvent, Observation);
    using WaitCaptureFrames = bool (*)(std::size_t);
    using FramePredicate = bool (*)(const CapturedFrame&);
    using SetCaptureWindow = void (*)(std::size_t, FramePredicate);
    using WaitCaptureSignal = bool (*)(std::size_t, FramePredicate);
    using CountCapture = std::size_t (*)();
    using StoreCapture = void (*)(bool);
}
