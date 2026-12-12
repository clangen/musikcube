#ifndef MUSIKCORE_SETTING_TYPES_H
#define MUSIKCORE_SETTING_TYPES_H

#include <musikcore/abi.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_settings
 * @{
 */

/** Selects the active field in a setting value. @ingroup c_settings */
typedef enum mc_setting_type MC_ENUM_BASE {
    MC_SETTING_BOOLEAN, /**< Use the boolean field. */
    MC_SETTING_INTEGER, /**< Use the signed integer field. */
    MC_SETTING_NUMBER, /**< Use the floating-point number field. */
    MC_SETTING_TEXT /**< Use the UTF-8 text field. */
} mc_setting_type;
MC_CHECK_ENUM(mc_setting_type);

/** Scalar settings data; the value type selects the active member. */
typedef union mc_setting_data {
    /** Value for MC_SETTING_BOOLEAN. */
    bool boolean;
    /** Signed value for MC_SETTING_INTEGER. */
    int32_t integer;
    /** Finite value for MC_SETTING_NUMBER. */
    double number;
    /** UTF-8 bytes for MC_SETTING_TEXT, valid during the call or callback. */
    mc_string_view text;
} mc_setting_data;

/** One typed settings value, used by application and plugin stores. */
typedef struct mc_setting_value {
    /** Selects the active member of data. */
    mc_setting_type type;
    /** Scalar value or text of the specified type. */
    mc_setting_data data;
} mc_setting_value;

/** One key/value pair in a settings update batch. */
typedef struct mc_setting_entry {
    /** Nonempty key scoped to the setting store. */
    mc_string_view key;
    /** Value to copy into the store. */
    mc_setting_value value;
} mc_setting_entry;

/** @} */

#ifdef __cplusplus
}
#endif

#endif
