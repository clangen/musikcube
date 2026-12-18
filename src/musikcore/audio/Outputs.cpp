//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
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

#include "pch.hpp"
#include "Outputs.h"
#include "../api-impl/common/error.h"
#include "../api-impl/common/primitives.h"
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/support/Settings.h>
#include <musikcore/support/SettingKeys.h>
#include <algorithm>

using namespace musik::core;
using namespace musik::core::audio;
using namespace musik::core::prefs;

namespace musik { namespace core { namespace audio { namespace outputs {
    namespace {
        api::Subscriptions<> reloadRequested;

#if defined(__APPLE__)
        constexpr char DefaultOutput[] = "CoreAudio";
#elif defined(WIN32)
        constexpr char DefaultOutput[] = "WASAPI";
#else
        constexpr char DefaultOutput[] = "PulseAudio";
#endif
        std::shared_ptr<Output> findByName(const std::string& name, const std::vector<std::shared_ptr<Output>>& list) {
            for (const auto& output : list) {
                if (output->Name() == name) {
                    return output;
                }
            }
            return {};
        }

        std::shared_ptr<Output> selectedOutput(const std::vector<std::shared_ptr<Output>>& list) {
            const auto prefs = Settings::ForComponent(components::Playback);
            const auto saved = prefs->GetString(keys::OutputPlugin);
            auto selected = findByName(saved == "AlsaOut" ? "ALSA" : saved, list);
            if (!selected) {
                selected = findByName(DefaultOutput, list);
            }
            if (!selected && !list.empty()) {
                selected = list.front();
            }
            return selected ? selected : std::make_shared<Output>();
        }

        mc_output_device deviceInfo(const Output::Device& device) {
            return { device.id.c_str(), device.name.c_str() };
        }
        std::string deviceKey(const std::string& pluginId) {
            return "output_device_" + pluginId;
        }
    }

    std::vector<std::shared_ptr<Output>> GetAllOutputs() {
        std::vector<std::shared_ptr<Output>> result;
        const auto providers = musik::core::plugin::ListOutputCapabilities();
        if (providers.empty()) {
            return result;
        }
        const auto prefs = Settings::ForComponent(components::Playback);
        for (const auto& provider : providers) {
            const auto& [factory] = provider.capabilities;
            result.push_back(std::make_shared<Output>(factory, provider.id, provider.name,
                prefs->GetString(deviceKey(provider.id)), musik::core::plugin::SettingsService(provider.name)));
        }
        std::sort(result.begin(), result.end(), [](const auto& left, const auto& right) {
            return std::string(left->Name()) < right->Name();
        });
        return result;
    }

    std::shared_ptr<Output> SelectedOutput() {
        return selectedOutput(GetAllOutputs());
    }

    void SelectOutput(const std::shared_ptr<Output>& output) {
        if (output) {
            Settings::ForComponent(components::Playback)->SetString(keys::OutputPlugin, output->Name());
        }
    }

    static mc_result Configure(const mc_context* context, const char* driver, const char* device) {
        if (!ffi::valid_text(driver, false) || !ffi::valid_text(device)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return plugin::Call(context, [&]() -> mc_result {
            const auto output = findByName(std::string(driver), GetAllOutputs());
            const std::string selected(device ? device : "");
            if (!output || !output->SetDefaultDevice(selected.c_str())) {
                return MC_ERROR_NOT_FOUND;
            }
            /* validate both selections before committing either setting. */
            return Settings::ForComponent(components::Playback)
                       ->SetValues({ { keys::OutputPlugin, std::string(output->Name()) },
                                       { deviceKey(output->Id()), selected } },
                           true)
                ? MC_OK
                : MC_ERROR_IO;
        });
    }

    static mc_result ReadConfiguration(
        const mc_context* context, const char* driver, mc_output_configuration_fn read, void* data)
    {
        if (!read || !ffi::valid_text(driver)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return plugin::Call(context, [&]() -> mc_result {
            const auto available = GetAllOutputs();
            const auto selected = driver && *driver ? findByName(std::string(driver), available)
                                                : selectedOutput(available);
            if (!selected) {
                return MC_ERROR_NOT_FOUND;
            }
            std::vector<const char*> drivers;
            for (const auto& output : available) {
                drivers.push_back(output->Name());
            }
            const auto list = selected->Devices();
            const auto pin = selected->PinnedDeviceId();
            mc_output_device selectedDevice { "", "" };
            std::vector<mc_output_device> devices;
            for (const auto& item : list) {
                const auto info = deviceInfo(item);
                devices.push_back(info);
                if (!pin.empty() && pin == item.id) {
                    selectedDevice = info;
                }
            }
            const auto transport = Settings::ForComponent(components::Playback)->GetInt(keys::Transport, 0);
            const mc_output_configuration configuration { drivers.data(), drivers.size(), selected->Name(),
                devices.data(), devices.size(), selectedDevice, static_cast<mc_output_transport>(transport) };
            read(data, &configuration);
            return MC_OK;
        });
    }
} } } }

mc_result MC_CALL mc_output_read_configuration(const mc_context* context, mc_output_configuration_fn read, void* data) {
    return outputs::ReadConfiguration(context, "", read, data);
}

mc_result MC_CALL mc_output_read_driver_configuration(const mc_context* context,
    const char* driver, mc_output_configuration_fn read, void* data)
{
    if (!ffi::valid_text(driver, false) || !read) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return outputs::ReadConfiguration(context, driver, read, data);
}

api::Subscriptions<>::Connection outputs::OnReload(std::function<void()> reload) {
    return reloadRequested.Subscribe(std::move(reload));
}

mc_result MC_CALL mc_output_reload(const mc_context* context) {
    return plugin::Call(context, [] {
        outputs::reloadRequested.Publish();
        return MC_OK;
    });
}

mc_result MC_CALL mc_output_configure(const mc_context* context, const char* driver, const char* deviceId) {
    return outputs::Configure(context, driver, deviceId);
}

mc_result MC_CALL mc_output_select_driver(const mc_context* context, const char* driver) {
    if (!ffi::valid_text(driver, false)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return plugin::Call(context, [&]() -> mc_result {
        const auto output = outputs::findByName(std::string(driver), outputs::GetAllOutputs());
        if (!output) {
            return MC_ERROR_NOT_FOUND;
        }
        outputs::SelectOutput(output);
        return MC_OK;
    });
}

mc_result MC_CALL mc_output_select_device(const mc_context* context, const char* driver, const char* deviceId) {
    if (!ffi::valid_text(driver, false) || !ffi::valid_text(deviceId)) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return plugin::Call(context, [&]() -> mc_result {
        const auto output = outputs::SelectedOutput();
        if (std::string_view(driver) != output->Name()) {
            return MC_ERROR_NOT_FOUND;
        }
        const std::string id(deviceId ? deviceId : "");
        if (!output->SetDefaultDevice(id.c_str())) {
            return MC_ERROR_NOT_FOUND;
        }
        Settings::ForComponent(components::Playback)->SetString(outputs::deviceKey(output->Id()), id.c_str());
        return MC_OK;
    });
}

mc_result MC_CALL mc_output_set_transport(mc_output_transport transport) {
    if (transport != MC_OUTPUT_GAPLESS && transport != MC_OUTPUT_CROSSFADE) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    return ffi::exception_barrier(nullptr, [&] {
        Settings::ForComponent(components::Playback)->SetInt(keys::Transport, static_cast<int>(transport));
        return MC_OK;
    });
}
