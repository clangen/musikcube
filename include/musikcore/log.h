#ifndef MUSIKCORE_LOG_H
#define MUSIKCORE_LOG_H

#include <musikcore/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_utilities
 * @{
 */

/** Severity of a log message. @ingroup c_utilities */
typedef enum mc_log_level MC_ENUM_BASE {
    MC_LOG_VERBOSE, /**< Detailed diagnostic information. */
    MC_LOG_INFO, /**< An informational message. */
    MC_LOG_WARNING, /**< A warning. */
    MC_LOG_ERROR /**< An error. */
} mc_log_level;
MC_CHECK_ENUM(mc_log_level);

/** Delivered on the context dispatcher. Text is borrowed until the callback returns. */
typedef void (MC_CALL *mc_log_fn)(void* user_data, mc_log_level level, mc_string_view tag, mc_string_view text);

/**
 * Queue a diagnostic from any thread. The logger copies both UTF-8 views.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_log_write(mc_log_level level, mc_string_view tag, mc_string_view text);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
