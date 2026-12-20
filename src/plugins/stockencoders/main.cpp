#include "FfmpegEncoder.h"
#include "LameEncoder.h"
#include <musikcore/plugin.h>
#include <musikcore/plugin/registration.hpp>
#include <musikcore/plugin/encoder.hpp>
#include <plugins/common/PluginVersion.h>

#include <algorithm>
#include <cctype>
#include <set>
#include <string>
#include <string_view>

namespace {
    const std::set<std::string> streamingFormats {
        ".ogg", "audio/ogg", ".opus", ".flac", "audio/flac", ".aac", "audio/aac"
    };

    const std::set<std::string> fileFormats {
        ".alac", ".m4a", ".wma", "audio/x-ms-wma", ".wv"
    };

    bool isMp3(std::string_view type) {
        return type == ".mp3" || type == "audio/mpeg";
    }

    std::string normalize(const char* text) {
        std::string result(text);
        std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        return result;
    }

    template<typename Work> mc_result invoke(Work&& work) noexcept {
        try {
            return work();
        }
        catch (...) {
            return MC_ERROR_INTERNAL;
        }
    }

    struct PluginState {
        mc_plugin_host host;
        mc_encoder_factory factory;
    };

    const mc_encoder_factory factoryTemplate {
        sizeof(mc_encoder_factory),
        nullptr,
        [](void*, const char* format, uint32_t* supported) {
            return invoke([&]() -> mc_result {
                const auto type = normalize(format);
                *supported = isMp3(type) || streamingFormats.count(type) || fileFormats.count(type);
                return MC_OK;
            });
        },
        [](void* context, const mc_plugin_services*, const char* format, mc_encoder* output, mc_error**) {
            return invoke([&]() -> mc_result {
                auto type = normalize(format);
                if (isMp3(type)) {
                    output->instance = new LameEncoder();
                    output->api = &musik::core::plugin::StreamingEncoderApi<LameEncoder>();
                }
                else {
                    output->instance = new FfmpegEncoder(type, static_cast<PluginState*>(context)->host);
                    output->api = streamingFormats.count(type)
                        ? &musik::core::plugin::StreamingEncoderApi<FfmpegEncoder>()
                        : &musik::core::plugin::BlockingEncoderApi<FfmpegEncoder>();
                }
                return MC_OK;
            });
        },
    };

    mc_result MC_CALL initialize(const mc_plugin_host* host, void** context, mc_error**) {
        return invoke([&]() -> mc_result {
            auto* state = new PluginState { *host, factoryTemplate };
            *context = state;
            state->factory.context = state;
            return musik::core::plugin::RegisterEncoder(*host, state->factory);
        });
    }
}

extern "C" MC_PLUGIN_API mc_result MC_CALL mc_plugin_get_api(
    uint32_t version, const mc_plugin_host* host, mc_plugin_api* plugin, mc_error** error)
{
    const auto status = mc_plugin_host_validate(version, host, plugin, error);
    if (status != MC_OK) {
        return status;
    }
    *plugin = MC_PLUGIN_API_DEFAULT;
    plugin->id = "d4d13803-a285-4481-ad1e-106131e0d523";
    plugin->name = "Stock Audio Encoders";
    plugin->version = musik::cube::PluginVersion;
    plugin->author = "clangen";
    plugin->initialize = initialize;
    plugin->shutdown = [](void* state) { delete static_cast<PluginState*>(state); };
    return MC_OK;
}
