#ifndef MUSIKCORE_LOCALE_H
#define MUSIKCORE_LOCALE_H

#include <musikcore/abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_utilities
 * @{
 */

/** Receive a locale name or translated string. Copy it before returning. */
typedef void (MC_CALL *mc_locale_text_fn)(void* user_data, mc_string_view text);

/**
 * Load locale resources and restore the selected locale. Subsequent lookups use the loaded
 * resources.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_locale_load(mc_string_view directory);

/**
 * Visit each available locale name before returning.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_locale_list(mc_locale_text_fn read, void* user_data);

/**
 * Read the name of the currently selected locale before returning.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_locale_read_selected(mc_locale_text_fn read, void* user_data);

/**
 * Select a loaded locale by name. An unknown name returns MC_ERROR_NOT_FOUND.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_locale_select(mc_string_view locale);

/**
 * Use the key itself when neither the selected nor default locale defines it.
 * @lifetime_callback{Values supplied to the callback}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_locale_translate(mc_string_view key, mc_locale_text_fn read, void* user_data);

/**
 * Read a signed 32-bit value from the selected locale's "integers" object, then the default
 * locale's. Returns MC_ERROR_NOT_FOUND when neither provides a valid integer. On failure, the output
 * remains unchanged.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_locale_read_integer(mc_string_view key, int32_t* value);

/** @} */

#ifdef __cplusplus
}
#endif

#endif
