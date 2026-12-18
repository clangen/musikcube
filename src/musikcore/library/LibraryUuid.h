#pragma once

#include <string_view>

namespace musik { namespace core { namespace library {
    inline bool IsLibraryUuid(std::string_view value) {
        if (value.size() != 36 || value[14] != '4' || std::string_view("89ab").find(value[19]) == std::string_view::npos) {
            return false;
        }
        for (size_t i = 0; i < value.size(); ++i) {
            const char c = value[i];
            const bool separator = i == 8 || i == 13 || i == 18 || i == 23;
            if (separator ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                return false;
            }
        }
        return true;
    }
} } }
