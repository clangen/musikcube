#ifndef MUSIKCORE_LOG_HPP
#define MUSIKCORE_LOG_HPP

#include <musikcore/detail/string.hpp>
#include <musikcore/log.h>

#include <string>
#include <string_view>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_utilities
     * @{
     */

    /**
     * Queue a message at the specified severity. The logger copies the tag and text before
     * returning.
     * @thread_any
     */
    inline mc_result WriteLog(mc_log_level level, std::string_view tag, std::string_view text) {
        if (detail::hasEmbeddedNull(tag) || detail::hasEmbeddedNull(text)) {
            return MC_ERROR_INVALID_ARGUMENT;
        }
        return mc_log_write(level, std::string(tag).c_str(), std::string(text).c_str());
    }

    /** @} */
} } }

#endif
