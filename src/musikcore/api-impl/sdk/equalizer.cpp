#include <musikcore/equalizer.h>
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/support/Settings.h>
#include "../common/error.h"
#include <cmath>

using namespace musik::core;

namespace {
    constexpr std::string_view EqualizerPluginId = "6f0ed53b-0f13-4220-9b0a-ca496b6421cc";

    auto findEqualizer() {
        const auto dsp = plugin::FindDspFactory(EqualizerPluginId);
        const auto name = dsp ? plugin::FindPluginName(EqualizerPluginId) : std::nullopt;
        return std::pair { dsp, name ? Settings::ForPlugin(*name) : nullptr };
    }

    void reloadEqualizer(const mc_context& context, const ffi::PluginRegistry::Capability<mc_dsp_factory>& dsp) {
        dsp.Invoke([](const mc_dsp_factory& factory) {
            factory.reload(factory.context);
            return MC_OK;
        });
        plugin::BroadcastEqualizerUpdated(context);
    }

    constexpr uint32_t EqualizerBands[] = {
        65, 92, 131, 185, 262, 370, 523, 740, 1047, 1480,
        2093, 2960, 4186, 5920, 8372, 11840, 16744, 22000,
    };
    static_assert(std::size(EqualizerBands) == MC_EQUALIZER_BAND_COUNT);
}

mc_result MC_CALL mc_equalizer_get_state(const mc_context* context, mc_equalizer_state* state) {
    if (!state) {
        return MC_ERROR_INVALID_ARGUMENT;
    }

    return plugin::Call(context, [&] {
        const auto [dsp, prefs] = findEqualizer();
        if (!prefs) {
            return MC_ERROR_UNSUPPORTED;
        }

        mc_equalizer_state snapshot = MC_EQUALIZER_STATE_DEFAULT;
        snapshot.enabled = prefs->GetBool("enabled", false);
        for (size_t i = 0; i < MC_EQUALIZER_BAND_COUNT; ++i) {
            snapshot.bands[i] = {
                .frequency = EqualizerBands[i],
                .gain = prefs->GetDouble(std::to_string(EqualizerBands[i]), 0.0),
            };
        }
        *state = snapshot;
        return MC_OK;
    });
}

mc_result MC_CALL mc_equalizer_set_enabled(const mc_context* context, bool enabled) {
    return plugin::Call(context, [&] {
        const auto [dsp, prefs] = findEqualizer();
        if (!prefs) {
            return MC_ERROR_UNSUPPORTED;
        }
        if (prefs->GetBool("enabled", false) != enabled) {
            prefs->SetBool("enabled", enabled);
            reloadEqualizer(*context, dsp);
        }
        return MC_OK;
    });
}

mc_result MC_CALL mc_equalizer_set_gains(const mc_context* context, const double* gains, size_t count) {
    if (!gains || count != MC_EQUALIZER_BAND_COUNT) {
        return MC_ERROR_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!std::isfinite(gains[i]) || gains[i] < -20.0 || gains[i] > 20.0) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
    }
    return plugin::Call(context, [&] {
        const auto [dsp, prefs] = findEqualizer();
        if (!prefs) {
            return MC_ERROR_UNSUPPORTED;
        }
        for (size_t i = 0; i < count; ++i) {
            prefs->SetDouble(std::to_string(EqualizerBands[i]), gains[i]);
        }
        reloadEqualizer(*context, dsp);
        return MC_OK;
    });
}
