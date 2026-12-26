#pragma once

#include <AudioUnit/AudioUnit.h>
#include <musikcore/plugin/output.hpp>
#include <plugins/common/OutputTimingEstimator.h>
#include <string_view>

namespace musik { namespace plugins { namespace coreaudio {
    /* the app selects a device on macOS. on iOS the system routes the active session. */
    mc_result VisitDevices(mc_output_device_fn read, void* data);
    mc_result ReadDefaultDevice(mc_output_device_fn read, void* data);
    mc_result ReadSampleRate(std::string_view id, double& rate);

    /* the caller owns any unit created here, including on a later device setup failure. */
    mc_result OpenOutputUnit(std::string_view id, AudioUnit& unit);

    inline mc_result CreateOutputUnit(OSType subtype, AudioUnit& unit) {
        const AudioComponentDescription description {
            .componentType = kAudioUnitType_Output,
            .componentSubType = subtype,
            .componentManufacturer = kAudioUnitManufacturer_Apple,
            .componentFlags = 0,
            .componentFlagsMask = 0,
        };
        const auto component = AudioComponentFindNext(nullptr, &description);
        if (!component || AudioComponentInstanceNew(component, &unit) != noErr) {
            return MC_ERROR_IO;
        }
        return MC_OK;
    }

    /* compare in host ticks before converting. a discontinuity can otherwise
    overflow the conversion in the render callback. */
    inline constexpr uint64_t MaxPresentationNanos = OutputTimingEstimator::MaxPresentationLeadSeconds * 1'000'000'000;
    extern const uint64_t MaxPresentationLead;
    uint64_t CurrentHostTime() noexcept;
    uint64_t HostTimeToNanos(uint64_t ticks) noexcept;
} } }
