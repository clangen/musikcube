#ifndef MUSIKCORE_EQUALIZER_HPP
#define MUSIKCORE_EQUALIZER_HPP

#include <musikcore/context.hpp>
#include <musikcore/equalizer.h>

#include <array>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_equalizer
     * @{
     */

    /** One gain in decibels per frequency band. */
    using EqualizerGains = std::array<double, MC_EQUALIZER_BAND_COUNT>;

    /**
     * Return the enabled setting and band gains. An unavailable equalizer returns an empty optional.
     * Other failures throw Error.
     * @thread_any
     */
    inline std::optional<mc_equalizer_state> ReadEqualizer(Context& context) {
        mc_equalizer_state state = MC_EQUALIZER_STATE_DEFAULT;
        const auto status = mc_equalizer_get_state(context.Get(), &state);
        if (status == MC_ERROR_UNSUPPORTED) {
            return std::nullopt;
        }
        if (status != MC_OK) {
            throw Error(status);
        }
        return state;
    }

    /**
     * Enable or bypass equalization while keeping the band gains.
     * @thread_any
     */
    inline mc_result SetEqualizerEnabled(Context& context, bool enabled) {
        return mc_equalizer_set_enabled(context.Get(), enabled);
    }

    /**
     * Set all band gains in frequency order. Each value must be finite and between -20 and +20 dB.
     * @thread_any
     */
    inline mc_result SetEqualizerGains(Context& context, const EqualizerGains& gains) {
        return mc_equalizer_set_gains(context.Get(), gains.data(), gains.size());
    }

    /** Register a listener on the context dispatcher. Keep the returned listener alive. @thread_any */
    [[nodiscard]] inline Listener RegisterEqualizerListener(Context& context, std::function<void(const mc_equalizer_event&)> callback) {
        return detail::registerListener(std::move(callback), [&](auto invoke, void* data, mc_subscription** out) {
            return mc_equalizer_register_listener(context.Get(), invoke, data, out);
        });
    }

    /** @} */
} } }

#endif
