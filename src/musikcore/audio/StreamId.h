#pragma once

#include <atomic>
#include <cstdint>

namespace musik { namespace core { namespace audio {
    /* a URI can play twice in a row. assign each stream its own ID so
    queued events remain distinct even after replacing the transport. */
    class StreamId {
    public:
        constexpr StreamId() noexcept = default;

        static StreamId New() noexcept {
            static std::atomic<uint64_t> next { 1 };
            return StreamId(next.fetch_add(1, std::memory_order_relaxed));
        }

        static constexpr StreamId FromValue(uint64_t value) noexcept { return StreamId(value); }
        constexpr uint64_t Value() const noexcept { return this->value; }
        constexpr explicit operator bool() const noexcept { return this->value != 0; }
        constexpr bool operator==(const StreamId&) const noexcept = default;

    private:
        explicit constexpr StreamId(uint64_t value) noexcept : value(value) {}

        uint64_t value = 0;
    };
} } }
