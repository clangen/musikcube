#pragma once

#include "OutputContract.h"
#include <cmath>

namespace output_contract {

    /* exercise the actual C table and device clock, including admission while
    paused. completion only returns storage; timing must reach the audible tail. */
    inline void CheckTiming(const mc_output_factory& factory, mc_output_options options) {
        void* instance = nullptr;
        const auto& api = *factory.instance_api;
        Require(factory.create(factory.context, nullptr, &instance, nullptr) == MC_OK, "create clock probe");
        Completion completion;
        auto callbacks = mc_output_callbacks MC_OUTPUT_CALLBACKS_DEFAULT;
        callbacks.context = &completion;
        callbacks.completed = Completed;
        callbacks.ready = Ready;
        const auto frames = options.format.sample_rate / 10;
        options.queue_capacity_frames = frames * 2;
        std::vector<float> samples(frames * options.format.channels, 0.0f);
        auto block = mc_output_buffer MC_OUTPUT_BUFFER_DEFAULT;
        block.token = 1;
        block.pcm.data = samples.data();
        block.pcm.frame_count = frames;
        block.pcm.format = options.format;
        Require(api.prepare(instance, &options, &callbacks, nullptr) == MC_OK, "prepare clock probe");
        Require(api.pause(instance) == MC_OK, "pause clock probe");
        Require(api.queue_audio_buffer(instance, &block) == MC_OK, "queue while clock paused");
        auto timing = mc_output_timing MC_OUTPUT_TIMING_DEFAULT;
        Require(api.get_timing(instance, &timing) == MC_OK && (timing.valid_flags & MC_OUTPUT_TIMING_PLAYED) &&
                (timing.valid_flags & MC_OUTPUT_TIMING_QUEUED) && (timing.valid_flags & MC_OUTPUT_TIMING_ESTIMATED),
            "timing includes estimated audible cursor and queue");
        Require(timing.frames_played_by_driver == 0 && timing.queued_seconds >= 0.099 &&
                std::isfinite(timing.queued_seconds),
            "paused queued audio remains pending");
        const auto generation = timing.generation;
        Require(api.resume(instance) == MC_OK, "resume clock probe");
        Require(api.drain(instance, nullptr) == MC_OK, "drain clock probe");
        Require(api.get_timing(instance, &timing) == MC_OK && (timing.valid_flags & MC_OUTPUT_TIMING_PLAYED) &&
                timing.frames_played_by_driver == frames, "drained clock accounts for the audible tail");
        Require(completion.count.load() == 1, "clock does not change token ownership");
        Require(api.stop(instance) == MC_OK, "stop clock probe");
        Require(api.get_timing(instance, &timing) == MC_OK && timing.valid_flags == 0, "stopped clock is unknown");
        options.queue_capacity_frames = frames * 4;
        Require(api.prepare(instance, &options, &callbacks, nullptr) == MC_OK, "reprepare clock probe");
        Require(api.get_timing(instance, &timing) == MC_OK && timing.generation != generation &&
                timing.frames_played_by_driver == 0,
            "reprepare resets cursor and changes generation");
        /* queue normally, without the pre-pause used above. this exercises
        the running-device timestamp path rather than paused queue estimates. */
        /* supply enough initial buffers for native startup priming. */
        for (unsigned i = 0; i < 3; ++i) {
            ++block.token;
            Require(api.queue_audio_buffer(instance, &block) == MC_OK, "queue on running clock");
        }
        /* drain is the device's completion barrier. intermediate cursor values
        depend on when the OS schedules the test; the estimator unit test drives
        those values with an explicit clock. */
        Require(api.drain(instance, nullptr) == MC_OK && completion.count.load() == 4,
            "running timing preserves complete native playback");
        Require(api.get_timing(instance, &timing) == MC_OK && (timing.valid_flags & MC_OUTPUT_TIMING_PLAYED) &&
                timing.frames_played_by_driver == frames * 3, "running clock accounts for all drained frames");
        Require(api.stop(instance) == MC_OK, "stop fresh clock generation");
        api.destroy(instance);
    }
}
