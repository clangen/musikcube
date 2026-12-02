#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace musik { namespace core {
    /* queued work can outlive the state that gave it meaning. capture the owner's
    version with the work and check it again before acting. for example, a play
    command for queue index 3 captures the queue version. if a reorder puts a
    different track at index 3, the version has changed and the command is rejected.
    a pending socket send checks the connection version for the same reason:
    reconnecting to the same server must not send an old command on the new connection.
    compare versions only within the same owner. */
    class StateVersion {
    public:
        constexpr StateVersion() noexcept = default;

        static constexpr StateVersion FromValue(std::uint64_t value) noexcept {
            return StateVersion(value);
        }

        constexpr std::uint64_t Value() const noexcept { return this->value; }

        void Advance() noexcept {
            if (this->value == (std::numeric_limits<std::uint64_t>::max)()) {
                std::fputs("musikcore: state version exhausted\n", stderr);
                std::abort();
            }
            ++this->value;
        }

        friend constexpr bool operator==(StateVersion lhs, StateVersion rhs) noexcept {
            return lhs.value == rhs.value;
        }

        friend constexpr bool operator!=(StateVersion lhs, StateVersion rhs) noexcept {
            return !(lhs == rhs);
        }

    private:
        explicit constexpr StateVersion(std::uint64_t value) noexcept : value(value) {}

        std::uint64_t value { 0 };
    };
} }
