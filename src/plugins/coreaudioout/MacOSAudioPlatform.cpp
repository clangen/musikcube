//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2007-2016 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "CoreAudioPlatform.h"
#include <CoreAudio/CoreAudio.h>
#include <CoreAudio/HostTime.h>
#include <CoreFoundation/CoreFoundation.h>
#include <cstring>
#include <string>
#include <vector>

namespace {
    /* CF strings are not guaranteed to expose a direct UTF-8 pointer. copy
    through the conversion API and release every retained property value. */
    std::string stringProperty(AudioDeviceID device, AudioObjectPropertySelector selector) {
        const AudioObjectPropertyAddress property {
            .mSelector = selector,
            .mScope = kAudioObjectPropertyScopeGlobal,
            .mElement = kAudioObjectPropertyElementMain,
        };
        CFStringRef value = nullptr;
        UInt32 bytes = sizeof(value);
        if (AudioObjectGetPropertyData(device, &property, 0, nullptr, &bytes, &value) != noErr || !value) {
            return {};
        }
        const auto length = CFStringGetMaximumSizeForEncoding(CFStringGetLength(value), kCFStringEncodingUTF8) + 1;
        std::string text(static_cast<size_t>(length), '\0');
        const bool copied = CFStringGetCString(value, text.data(), length, kCFStringEncodingUTF8);
        CFRelease(value);
        if (!copied) {
            return {};
        }
        text.resize(std::strlen(text.c_str()));
        return text;
    }

    AudioDeviceID defaultDevice() {
        const AudioObjectPropertyAddress property {
            .mSelector = kAudioHardwarePropertyDefaultOutputDevice,
            .mScope = kAudioObjectPropertyScopeGlobal,
            .mElement = kAudioObjectPropertyElementMain,
        };
        AudioDeviceID device = kAudioObjectUnknown;
        UInt32 bytes = sizeof(device);
        AudioObjectGetPropertyData(kAudioObjectSystemObject, &property, 0, nullptr, &bytes, &device);
        return device;
    }

    bool hasOutput(AudioDeviceID device) {
        const AudioObjectPropertyAddress property {
            .mSelector = kAudioDevicePropertyStreamConfiguration,
            .mScope = kAudioDevicePropertyScopeOutput,
            .mElement = kAudioObjectPropertyElementMain,
        };
        UInt32 bytes = 0;
        if (AudioObjectGetPropertyDataSize(device, &property, 0, nullptr, &bytes) != noErr ||
            bytes < sizeof(AudioBufferList))
        {
            return false;
        }
        std::vector<unsigned char> storage(bytes);
        auto* buffers = reinterpret_cast<AudioBufferList*>(storage.data());
        if (AudioObjectGetPropertyData(device, &property, 0, nullptr, &bytes, buffers) != noErr) {
            return false;
        }
        for (UInt32 i = 0; i < buffers->mNumberBuffers; ++i) {
            if (buffers->mBuffers[i].mNumberChannels) {
                return true;
            }
        }
        return false;
    }

    mc_result visitDevice(AudioDeviceID device, mc_output_device_fn read, void* data) {
        if (device == kAudioObjectUnknown || !hasOutput(device)) {
            return MC_ERROR_NOT_FOUND;
        }
        const auto id = stringProperty(device, kAudioDevicePropertyDeviceUID);
        const auto name = stringProperty(device, kAudioObjectPropertyName);
        if (id.empty() || name.empty()) {
            return MC_ERROR_NOT_FOUND;
        }
        const mc_output_device item {
            .id = id.c_str(),
            .name = name.c_str(),
        };
        read(data, &item);
        return MC_OK;
    }

    AudioDeviceID findDevice(std::string_view id) {
        if (id.empty()) {
            return defaultDevice();
        }
        const AudioObjectPropertyAddress property {
            .mSelector = kAudioHardwarePropertyTranslateUIDToDevice,
            .mScope = kAudioObjectPropertyScopeGlobal,
            .mElement = kAudioObjectPropertyElementMain,
        };
        CFStringRef uid = CFStringCreateWithBytes(
            kCFAllocatorDefault, reinterpret_cast<const UInt8*>(id.data()), id.size(), kCFStringEncodingUTF8, false);
        if (!uid) {
            return kAudioObjectUnknown;
        }
        AudioDeviceID device = kAudioObjectUnknown;
        UInt32 bytes = sizeof(device);
        const auto result =
            AudioObjectGetPropertyData(kAudioObjectSystemObject, &property, sizeof(uid), &uid, &bytes, &device);
        CFRelease(uid);
        return result == noErr ? device : kAudioObjectUnknown;
    }
}

namespace musik { namespace plugins { namespace coreaudio {
    const uint64_t MaxPresentationLead = AudioConvertNanosToHostTime(MaxPresentationNanos);

    uint64_t CurrentHostTime() noexcept {
        return AudioGetCurrentHostTime();
    }

    uint64_t HostTimeToNanos(uint64_t ticks) noexcept {
        return AudioConvertHostTimeToNanos(ticks);
    }

    mc_result OpenOutputUnit(std::string_view id, AudioUnit& unit) {
        const auto device = findDevice(id);
        if (device == kAudioObjectUnknown) {
            return MC_ERROR_NOT_FOUND;
        }

        /* the default unit follows system changes. a HAL unit stays on the selected device. */
        if (id.empty()) {
            return CreateOutputUnit(kAudioUnitSubType_DefaultOutput, unit);
        }

        const auto result = CreateOutputUnit(kAudioUnitSubType_HALOutput, unit);
        if (result != MC_OK) {
            return result;
        }
        if (AudioUnitSetProperty(unit, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &device,
                sizeof(device)) != noErr)
        {
            return MC_ERROR_IO;
        }
        return MC_OK;
    }

    mc_result VisitDevices(mc_output_device_fn read, void* data) {
        const AudioObjectPropertyAddress property {
            .mSelector = kAudioHardwarePropertyDevices,
            .mScope = kAudioObjectPropertyScopeGlobal,
            .mElement = kAudioObjectPropertyElementMain,
        };
        UInt32 bytes = 0;
        if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &property, 0, nullptr, &bytes) != noErr) {
            return MC_ERROR_IO;
        }
        std::vector<AudioDeviceID> devices(bytes / sizeof(AudioDeviceID));
        if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &property, 0, nullptr, &bytes, devices.data()) !=
            noErr)
        {
            return MC_ERROR_IO;
        }
        for (const auto device : devices) {
            visitDevice(device, read, data);
        }
        return MC_OK;
    }

    mc_result ReadDefaultDevice(mc_output_device_fn read, void* data) {
        return visitDevice(defaultDevice(), read, data);
    }

    mc_result ReadSampleRate(std::string_view id, double& rate) {
        const auto device = findDevice(id);
        if (device == kAudioObjectUnknown) {
            return MC_ERROR_NOT_FOUND;
        }
        const AudioObjectPropertyAddress property {
            .mSelector = kAudioDevicePropertyNominalSampleRate,
            .mScope = kAudioObjectPropertyScopeGlobal,
            .mElement = kAudioObjectPropertyElementMain,
        };
        UInt32 bytes = sizeof(rate);
        if (AudioObjectGetPropertyData(device, &property, 0, nullptr, &bytes, &rate) != noErr) {
            return MC_ERROR_IO;
        }
        return MC_OK;
    }
} } }
