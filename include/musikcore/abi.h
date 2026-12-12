#ifndef MUSIKCORE_ABI_H
#define MUSIKCORE_ABI_H

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define MC_CALL __cdecl
#if defined(MC_BUILDING_SHARED)
#define MC_API __declspec(dllexport)
#elif defined(MC_USING_SHARED)
#define MC_API __declspec(dllimport)
#else
#define MC_API
#endif
#define MC_PLUGIN_API __declspec(dllexport)
#elif defined(__GNUC__) || defined(__clang__)
#define MC_CALL
#define MC_API __attribute__((visibility("default")))
#define MC_PLUGIN_API __attribute__((visibility("default")))
#else
#define MC_CALL
#define MC_API
#define MC_PLUGIN_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Keep enum fields the same width for C and C++ callers. C11 chooses
   the underlying type, so reject options that would change the ABI. */
#ifdef __cplusplus
#define MC_ENUM_BASE : uint32_t
#define MC_CHECK_ENUM(type) static_assert(sizeof(type) == sizeof(uint32_t), "musikcore requires 32-bit enums")
#else
#define MC_ENUM_BASE
#define MC_CHECK_ENUM(type) _Static_assert(sizeof(type) == sizeof(uint32_t), "musikcore requires 32-bit enums")
#endif

/* ABI versions encode the major and minor numbers in 16 bits each. */
#define MC_ABI_VERSION_ENCODE(major, minor) \
    ((((uint32_t)(major) & UINT32_C(0xffff)) << 16) | ((uint32_t)(minor) & UINT32_C(0xffff)))
#define MC_ABI_VERSION_MAJOR(version) ((uint16_t)((uint32_t)(version) >> 16))
#define MC_ABI_VERSION_MINOR(version) ((uint16_t)(version))
#define MC_ABI_VERSION MC_ABI_VERSION_ENCODE(0, 3)

MC_API uint32_t MC_CALL mc_abi_version(void);

/** Result of a musikcore operation. MC_OK indicates success. @ingroup c_api */
typedef enum mc_result
#ifdef __cplusplus
    : int32_t
#endif
{
#if !defined(__cplusplus) || defined(MC_DOXYGEN)
    /** Reserved for the C enum’s signed representation. API calls never return this value. */
    MC_RESULT_MIN_REPRESENTATION = INT32_MIN,
#endif
    MC_OK = 0, /**< The operation succeeded. */
    MC_ERROR_INVALID_ARGUMENT = 1, /**< An argument is missing or has an invalid value. */
    MC_ERROR_NOT_FOUND = 2, /**< The requested item could not be found. */
    MC_ERROR_UNSUPPORTED = 3, /**< This operation is unavailable. */
    MC_ERROR_BUSY = 4, /**< The operation cannot run right now. */
    MC_ERROR_CANCELLED = 5, /**< The request was cancelled. */
    MC_ERROR_IO = 6, /**< An input or output operation failed. */
    MC_ERROR_PLUGIN = 7, /**< A plugin reported a failure. */
    MC_ERROR_INTERNAL = 8, /**< An internal error prevented completion. */
    MC_ERROR_BUFFER_TOO_SMALL = 9, /**< The supplied buffer is too small. */
    MC_ERROR_QUEUE_FULL = 10, /**< The queue has no room for another request. */
    MC_ERROR_STALE_SNAPSHOT = 11, /**< The supplied selection or handle is out of date. */
    MC_ERROR_IN_FLIGHT = 12, /**< The write is already running and can no longer be cancelled. */
    MC_ERROR_OUTCOME_UNKNOWN = 13, /**< The write may have taken effect. Check the current state before retrying. */
    MC_ERROR_WRONG_THREAD = 14, /**< Call this function on its required thread. */
    MC_ERROR_REQUEST_TOO_LARGE = 15 /**< The request exceeds the supported size limit. */
} mc_result;
MC_CHECK_ENUM(mc_result);

/* Non-owning UTF-8 view. Keep the backing storage alive while using it.
   Copy the bytes for longer use. The view itself needs no cleanup. */
typedef struct mc_string_view {
    /* Non-owning UTF-8 pointer; lifetime is set by the supplying API. Null is allowed for an empty view. */
    const char *data;
    /* Byte count, excluding any terminating NUL. */
    size_t length;
} mc_string_view;

/* Byte view that does not own or extend the lifetime of its storage. */
typedef struct mc_byte_view {
    /* Non-owning byte pointer; lifetime is set by the supplying API. Null is allowed for an empty view. */
    const uint8_t *data;
    /* Number of readable bytes. */
    size_t length;
} mc_byte_view;

/* format of interleaved native-endian float32 PCM. decoders, processing, and
outputs share this representation; device-specific conversion stays in outputs. */
typedef struct mc_audio_format {
    /* size of this struct in bytes. */
    uint32_t struct_size;
    /* sample frames per second. zero means unset. */
    uint32_t sample_rate;
    /* samples per interleaved frame. zero means unset. */
    uint32_t channels;
    /* channel layout identifier. zero means unspecified. */
    uint32_t channel_layout;
} mc_audio_format;

#define MC_AUDIO_FORMAT_DEFAULT { sizeof(mc_audio_format), 0, 0, 0 }

/* writable interleaved float32 PCM view; does not own or extend storage lifetime. */
typedef struct mc_audio_buffer_view {
    /* size of this struct in bytes. */
    uint32_t struct_size;
    /* non-owning interleaved float32 samples, valid during write access.
    null for the default empty view. */
    float *data;
    /* number of populated frames. */
    size_t frame_count;
    /* number of frames the storage can hold. */
    size_t frame_capacity;
    /* format of the interleaved PCM frames. */
    mc_audio_format format;
} mc_audio_buffer_view;

#define MC_AUDIO_BUFFER_VIEW_DEFAULT { sizeof(mc_audio_buffer_view), NULL, 0, 0, MC_AUDIO_FORMAT_DEFAULT }

typedef struct mc_error mc_error;

/* Returns MC_ERROR_INVALID_ARGUMENT for a null handle. */
MC_API mc_result MC_CALL mc_error_get_code(const mc_error *error);
/* Error-owned message, valid until error destruction. A null handle returns an empty view. */
MC_API mc_string_view MC_CALL mc_error_get_message(const mc_error *error);
/* Consumes the handle and clears the caller's slot. Null is accepted. */
MC_API void MC_CALL mc_error_destroy(mc_error **error);

#ifdef __cplusplus
}
#endif

#endif
