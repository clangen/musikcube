#include "CoreAudioPlatform.h"
#import <AVFAudio/AVFAudio.h>
#include <mach/mach_time.h>

namespace {
    constexpr char systemOutput[] = "system";

    /* read the clock conversion once outside the render callback. */
    const auto clockScale = [] {
        mach_timebase_info_data_t scale {};
        mach_timebase_info(&scale);
        return scale;
    }();
}

namespace musik { namespace plugins { namespace coreaudio {
    const uint64_t MaxPresentationLead = MaxPresentationNanos * clockScale.denom / clockScale.numer;

    uint64_t CurrentHostTime() noexcept {
        return mach_absolute_time();
    }

    uint64_t HostTimeToNanos(uint64_t ticks) noexcept {
        return ticks * clockScale.numer / clockScale.denom;
    }

    mc_result OpenOutputUnit(std::string_view id, AudioUnit& unit) {
        if (!id.empty() && id != systemOutput) {
            return MC_ERROR_NOT_FOUND;
        }

        @autoreleasepool {
            AVAudioSession* session = AVAudioSession.sharedInstance;
            if (![session setCategory:AVAudioSessionCategoryPlayback error:nil] || ![session setActive:YES error:nil]) {
                return MC_ERROR_IO;
            }
        }

        return CreateOutputUnit(kAudioUnitSubType_RemoteIO, unit);
    }

    mc_result VisitDevices(mc_output_device_fn read, void* data) {
        return ReadDefaultDevice(read, data);
    }

    mc_result ReadDefaultDevice(mc_output_device_fn read, void* data) {
        const mc_output_device device {
            .id = systemOutput,
            .name = "System output",
        };
        read(data, &device);
        return MC_OK;
    }

    mc_result ReadSampleRate(std::string_view id, double& rate) {
        if (!id.empty() && id != systemOutput) {
            return MC_ERROR_NOT_FOUND;
        }

        @autoreleasepool {
            rate = AVAudioSession.sharedInstance.sampleRate;
        }
        return MC_OK;
    }
} } }
