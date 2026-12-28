#pragma once
#include <cmath>

namespace tray {
    /* both windows reverse from the last visible frame. shorten the return
    trip so a second click near the start still feels immediate. */
    struct Transition {
        static constexpr unsigned ShowMs = 200;
        static constexpr unsigned HideMs = 130;

        bool show;
        double from;

        unsigned Duration() const {
            return static_cast<unsigned>(std::lround(this->show ? ShowMs * (1 - this->from) : HideMs * this->from));
        }

        double Opacity(double t) const {
            return this->show ? 1 - (1 - this->from) * (1 - t) * (1 - t) : this->from * (1 - t * t);
        }
    };
}
