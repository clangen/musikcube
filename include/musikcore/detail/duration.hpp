#ifndef MUSIKCORE_DETAIL_DURATION_HPP
#define MUSIKCORE_DETAIL_DURATION_HPP

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace musik { namespace core { namespace api { namespace detail {
    inline std::optional<std::chrono::duration<double>> parseDuration(std::string_view text) {
        if (text.empty()) {
            return std::nullopt;
        }

        /* most indexed durations are whole seconds and can be read without allocating. */
        std::uint64_t whole = 0;
        const auto end = text.data() + text.size();
        const auto parsed = std::from_chars(text.data(), end, whole);
        if (parsed.ec == std::errc{} && parsed.ptr == end) {
            return std::chrono::duration<double>(whole);
        }

        std::istringstream input { std::string(text) };
        input.imbue(std::locale::classic());
        double seconds;
        if (!(input >> std::noskipws >> seconds) || !input.eof() || !std::isfinite(seconds) || seconds < 0) {
            return std::nullopt;
        }
        return std::chrono::duration<double>(seconds);
    }
} } } }

#endif
