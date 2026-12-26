#pragma once

#include <algorithm>
#include <map>
#include <optional>

namespace appkit {
    constexpr double selectionDuration = 0.220;
    constexpr double hoverDuration = 0.110;
    constexpr double branchDuration = 0.135;

    /* reversing a transition starts at the currently visible value. */
    class Transition {
    public:
        Transition(double from, double to, double start, double duration)
        : from(from)
        , to(to)
        , start(start)
        , duration(duration) {}

        double Value(double now) const {
            double t = std::clamp((now - this->start) / this->duration, 0., 1.);
            return this->from + (this->to - this->from) * t * t * (3 - 2 * t);
        }

        bool Finished(double now) const { return now - this->start >= this->duration; }

    private:
        double from, to, start, duration;
    };

    /* keep outgoing rows only until their fades end, even across rapid selection changes. */
    template<class Key> class Crossfade {
    public:
        void Select(std::optional<Key> next, double now, double duration) {
            if (!duration) {
                this->changes.clear();
            }
            else if (next != this->current) {
                if (this->current) {
                    auto key = *this->current;
                    this->changes.insert_or_assign(key, Transition(Value(key, now), 0, now, duration));
                }
                if (next) {
                    this->changes.insert_or_assign(*next, Transition(Value(*next, now), 1, now, duration));
                }
            }
            this->current = next;
        }

        double Value(const Key& key, double now) const {
            auto it = this->changes.find(key);
            return it == this->changes.end() ? double(this->current == key) : it->second.Value(now);
        }

        bool Advance(double now) {
            for (auto it = this->changes.begin(); it != this->changes.end();) {
                if (it->second.Finished(now)) {
                    it = this->changes.erase(it);
                }
                else {
                    ++it;
                }
            }
            return !this->changes.empty();
        }

    private:
        std::optional<Key> current;
        std::map<Key, Transition> changes;
    };
}
