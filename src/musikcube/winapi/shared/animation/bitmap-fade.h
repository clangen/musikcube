#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>

namespace wtl {
    // Paint the previous bitmap first. When a new opaque bitmap fades over it,
    // keep the previous one at its original opacity to avoid a dip in brightness.
    struct BitmapFade {
        double progress = 1;
        double previous = 0;

        double Outgoing(bool incoming) const { return incoming ? previous : previous * (1 - progress); }

        template<class Picture, class Paint>
        void PaintLayers(const Picture& outgoing, const Picture& incoming, Paint draw) const {
            const auto alpha = [](double opacity) {
                return static_cast<BYTE>(std::lround(255 * std::clamp(opacity, 0.0, 1.0)));
            };
            if (outgoing) {
                draw(outgoing, alpha(Outgoing(bool(incoming))));
            }
            if (incoming) {
                draw(incoming, alpha(progress));
            }
        }
    };
}
