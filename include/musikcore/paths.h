#ifndef MUSIKCORE_PATHS_H
#define MUSIKCORE_PATHS_H

#include <musikcore/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_utilities
 * @{
 */

/** Selects which application path to look up. @ingroup c_utilities */
typedef enum mc_path_kind MC_ENUM_BASE {
    MC_PATH_APPLICATION, /**< The application directory. */
    MC_PATH_HOME, /**< The home directory. */
    MC_PATH_DATA, /**< The directory for application data. */
    MC_PATH_PLUGINS /**< The plugin directory. */
} mc_path_kind;
MC_CHECK_ENUM(mc_path_kind);

/** Read the path before returning. Copy the string to keep it. */
typedef void (MC_CALL *mc_path_fn)(void* user_data, mc_string_view path);

/**
 * Visit a UTF-8 directory path inline. The view expires on return from the callback. Reading the
 * data directory attempts to create it if needed.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_path_read(mc_path_kind kind, mc_path_fn read, void* user_data);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
