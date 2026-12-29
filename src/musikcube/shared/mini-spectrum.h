#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace mini {
    /* the light surface crosses middle gray on its way to navy here.
    fade the wash out at that point so a bright cover can't obscure white text. */
    constexpr float ArtworkInkThreshold = .57f;

    inline float WashStrength(float cover) {
        return cover < ArtworkInkThreshold
            ? 1 - cover / ArtworkInkThreshold
            : (cover - ArtworkInkThreshold) / (1 - ArtworkInkThreshold);
    }

    /* all positions use the same logical coordinates as the text renderer. */
    struct TextBounds {
        float left = 0, top = 0, right = 0, bottom = 0;
    };

    using MetadataBounds = std::array<TextBounds, 3>;

    /* keep peaks visible across the full width when there's no sleeve.
    soften only the cells near the actual text, including long titles. */
    inline float BarOpacity(float column, float height, bool lit, float cover, const MetadataBounds& labels, float x,
        float y, bool thumbnail = false)
    {
        constexpr float peak = .69f, spread = .17f, edge = .15f;
        const float distance = (column - peak) / spread;
        const float strength = edge + (1 - edge) * std::exp(-distance * distance);
        const float rise = std::min(1.f, height / .78f);
        const float fade = std::max(thumbnail ? .18f : 0.f, rise * rise);
        const float artwork = strength * fade * (lit ? .83f : .08f);
        if (cover >= 1) {
            return artwork;
        }

        float opacity = strength * fade * .045f;
        if (lit) {
            const float left = std::clamp((peak - column) / .18f, 0.f, 1.f);
            const float vertical =
                thumbnail ? fade : std::pow(rise, 1.08f) * std::clamp((height - .12f) / .25f, 0.f, 1.f);
            opacity = .54f * vertical * (strength + .9f * left * (1 - strength));
        }

        float nearest = 1;
        for (const auto& label : labels) {
            if (label.right > label.left) {
                const float dx = std::max({ 0.f, label.left - x, x - label.right }) / 27;
                const float dy = std::max({ 0.f, label.top - y, y - label.bottom }) / 14;
                nearest = std::min(nearest, dx * dx + dy * dy);
            }
        }
        const float shield = .42f + .58f * std::sqrt(nearest);
        const float blend = opacity + (artwork - opacity) * cover;
        return blend * (shield + (1 - shield) * cover * WashStrength(cover));
    }
}
