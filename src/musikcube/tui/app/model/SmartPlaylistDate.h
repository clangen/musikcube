#pragma once

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <ctime>
#include <string>

namespace musik { namespace cube { namespace smartdate {
    /* keep the UTC offset explicit so the two occurrences of a fall-back hour remain distinct. */
    inline std::string Display(int64_t seconds) {
        const auto time = static_cast<std::time_t>(seconds);
        std::tm local {};
#ifdef _WIN32
        const bool valid = localtime_s(&local, &time) == 0;
#else
        const bool valid = localtime_r(&time, &local) != nullptr;
#endif
        if (!valid || local.tm_year < 0 || local.tm_year > 8099 || static_cast<int64_t>(time) != seconds) {
            return std::to_string(seconds);
        }
        using namespace std::chrono;
        const auto day = sys_days(year(local.tm_year + 1900) / (local.tm_mon + 1) / local.tm_mday);
        const auto wall = day + hours(local.tm_hour) + minutes(local.tm_min) + std::chrono::seconds(local.tm_sec);
        const auto delta = (wall - sys_seconds(std::chrono::seconds(seconds))).count();
        if (delta % 60) {
            return std::to_string(seconds);
        }
        const auto offset = std::abs(delta / 60);
        char buffer[40];
        std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d %c%02d%02d", local.tm_year + 1900,
            local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec, delta < 0 ? '-' : '+',
            static_cast<int>(offset / 60), static_cast<int>(offset % 60));
        return buffer;
    }

    inline std::string Parse(const std::string& input) {
        /* keep invalid or incomplete text for inline validation by the draft. */
        int y, month, d, h, m, s, oh, om;
        char sign;
        if (input.size() != 25 ||
            std::sscanf(
                input.c_str(), "%4d-%2d-%2d %2d:%2d:%2d %c%2d%2d", &y, &month, &d, &h, &m, &s, &sign, &oh, &om) != 9 ||
            (sign != '+' && sign != '-'))
        {
            return input;
        }
        using namespace std::chrono;
        const auto day = year(y) / month / d;
        if (!day.ok()) {
            return input;
        }
        const auto utc =
            sys_days(day) + hours(h) + minutes(m) + seconds(s) - (sign == '-' ? -1 : 1) * (hours(oh) + minutes(om));
        const auto value = utc.time_since_epoch().count();
        return Display(value) == input ? std::to_string(value) : input;
    }
} } }
