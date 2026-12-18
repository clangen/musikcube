#ifndef MUSIKCORE_DETAIL_STRING_HPP
#define MUSIKCORE_DETAIL_STRING_HPP

#include <string_view>

namespace musik { namespace core { namespace api { namespace detail {
    /* a C string would silently select the path or identifier before the first NUL. */
    inline bool hasEmbeddedNull(std::string_view value) noexcept {
        return value.find('\0') != std::string_view::npos;
    }
} } } }

#endif
