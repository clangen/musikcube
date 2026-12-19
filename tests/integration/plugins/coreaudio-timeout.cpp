#include <musikcore/player.hpp>
#include <musikcore/api-impl/sdk/player-handle.h>
#include <plugins/coreaudioout/CoreAudioOut.h>

#include <cstdio>
#include <mutex>

/* The isolated test loads just CoreAudio and a decoder. Read the same ring the
   AudioUnit renders from, without taking a lock on the render thread. */
void reportCoreAudioTimeout(const musik::core::api::Player& player, const char* when) {
    std::fprintf(stderr, "CoreAudio playback diagnostics (%s)\n", when);
    auto& session = *player.Get()->session;
    std::unique_lock sessionLock(session.mutex, std::try_to_lock);
    if (!sessionLock) {
        std::fprintf(stderr, "CoreAudio timeout: player state busy\n");
        return;
    }
    if (session.track) {
        std::fprintf(stderr, "CoreAudio timeout: seek pending=%s\n", session.track->HasPendingSeek() ? "yes" : "no");
    }
    else {
        std::fprintf(stderr, "CoreAudio timeout: no active track\n");
    }
    const auto output = session.output;
    sessionLock.unlock();
    if (!output) {
        std::fprintf(stderr, "CoreAudio timeout: no output\n");
        return;
    }
    std::unique_lock outputLock(output->lifecycle, std::try_to_lock);
    if (!outputLock) {
        std::fprintf(stderr, "CoreAudio timeout: output lifecycle busy\n");
        return;
    }
    if (!output->instance || output->Id() != "7277a19f-a5f7-4123-ac2d-c36273097b72") {
        std::fprintf(stderr, "CoreAudio timeout: no CoreAudio instance\n");
        return;
    }
    const auto& device = *static_cast<const CoreAudioOut*>(output->instance);
    std::fprintf(stderr, "CoreAudio timeout: ring frames read=%llu written=%llu, ready at read frame=%llu\n",
        static_cast<unsigned long long>(device.read.load()), static_cast<unsigned long long>(device.written.load()),
        static_cast<unsigned long long>(device.readyAtReadFrame.load()));
    std::fprintf(stderr,
        "CoreAudio timeout: %llu callbacks, %llu requested frames, %llu underrun frames, "
        "max callback lateness %.2f ms, %llu implausible timestamps\n",
        device.renderCalls.load(), device.requestedFrames.load(), device.underrunFrames.load(),
        device.maxLateness.load() / 1e6, device.rejectedTimestamps.load());
    auto timing = mc_output_timing MC_OUTPUT_TIMING_DEFAULT;
    if (device.GetTiming(timing) == MC_OK) {
        std::fprintf(stderr, "CoreAudio timeout: generation=%llu played=%llu queued=%.3fs\n", timing.generation,
            timing.frames_played_by_driver, timing.queued_seconds);
    }
}
