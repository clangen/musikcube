#pragma once
#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

namespace wtl {
    /* keep each running sweep in place when another tab moves or finishes. */
    class ActivityPhases {
    public:
        double For(int key);

        /* all tabs share a width. changing it should change speed without
        moving the current position. bound the step after a busy UI frame. */
        double Advance(double seconds, int logicalWidth) {
            const double period = std::clamp(1.1 + 0.004 * logicalWidth, 1.35, 1.85);
            if (this->previous) {
                const double elapsed = std::min(seconds - *this->previous, 0.025);
                this->cycle = std::fmod(this->cycle + elapsed / period, 1.0);
            }
            this->previous = seconds;
            return this->cycle;
        }

        template<class Active> void Retain(Active active) {
            const auto done = [&](const auto& entry) {
                return !active(entry.second);
            };
            this->phases.erase(std::remove_if(this->phases.begin(), this->phases.end(), done), this->phases.end());
        }

    private:
        std::vector<std::pair<double, int>> phases;
        std::optional<double> previous;
        double cycle = 0;
    };

    /* normalized positions on the rail. the head wraps before the tail. */
    struct ActivitySweep {
        float tail = 0.31f;
        float head = 0.69f;

        static ActivitySweep At(double cycles) {
            const float phase = float(cycles - std::floor(cycles));
            const float head = phase + 0.28f;

            /* blend linear travel with smoothstep to keep both ends moving through the wrap. */
            const auto ease = [](float t) {
                return 0.5f * t + 0.5f * t * t * (3 - 2 * t);
            };
            return { ease(phase), ease(head > 1 ? head - 1 : head) };
        }
    };
}
