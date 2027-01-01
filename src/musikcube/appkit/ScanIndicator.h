#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace appkit {
    inline double ScanPeriod(double railWidth) {
        return std::clamp(1.1 + 0.004 * railWidth, 1.35, 1.85);
    }

    struct ScanStroke {
        double tail, head;
    };

    /* ease each end separately so the stroke can straddle the wrap. */
    inline ScanStroke ScanSegment(double phase, bool reduceMotion) {
        if (reduceMotion) {
            return { 0.31, 0.69 };
        }
        auto ease = [](double t) {
            t -= std::floor(t);
            return 0.5 * (t + t * t * (3 - 2 * t));
        };
        return { ease(phase), ease(phase + 0.28) };
    }

    inline double ScanOffset(std::vector<double> offsets, double random) {
        if (offsets.empty()) {
            return random;
        }
        std::sort(offsets.begin(), offsets.end());
        double start = offsets.back();
        double gap = 1 + offsets.front() - start;
        for (size_t i = 1; i < offsets.size(); ++i) {
            if (offsets[i] - offsets[i - 1] > gap) {
                start = offsets[i - 1];
                gap = offsets[i] - start;
            }
        }
        return std::fmod(start + gap * (0.4 + 0.2 * random), 1.);
    }
}
