#include <musikcore/abi.h>
#include <musikcore/library.h>

#include <type_traits>
#include "primitives.h"

/* C++ must see ordinary C-compatible layouts, not compiler-specific class ABI. */
static_assert(std::is_same<std::underlying_type<mc_result>::type, int32_t>::value, "result type");
static_assert(std::is_standard_layout<mc_string_view>::value, "string layout");
static_assert(std::is_standard_layout<mc_byte_view>::value, "byte layout");
static_assert(std::is_standard_layout<mc_audio_format>::value, "audio format layout");
static_assert(std::is_standard_layout<mc_audio_buffer_view>::value, "audio buffer view layout");
static_assert(std::is_standard_layout<mc_library_scope>::value, "scope layout");
static_assert(std::is_standard_layout<mc_library_source_filter>::value, "source filter layout");
static_assert(std::is_standard_layout<mc_playlist_create_options>::value, "playlist options layout");
constexpr mc_library_scope default_scope = MC_LIBRARY_SCOPE_DEFAULT;
constexpr mc_library_source_filter default_sources = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
constexpr mc_playlist_create_options default_playlist = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
static_assert(
    default_scope.struct_size == sizeof(mc_library_scope) && !default_scope.sources, "unrestricted scope default");
static_assert(
    default_sources.struct_size == sizeof(mc_library_source_filter) && !default_sources.ids && !default_sources.count,
    "empty source filter default");
static_assert(default_playlist.struct_size == sizeof(mc_playlist_create_options) &&
        default_playlist.ownership == MC_PLAYLIST_GLOBAL && !default_playlist.source_id,
    "global playlist default");
constexpr mc_replay_gain_values default_gain = MC_REPLAY_GAIN_VALUES_DEFAULT;
static_assert(default_gain.struct_size == sizeof(mc_replay_gain_values) && !default_gain.track_gain.present &&
    !default_gain.track_peak.present && !default_gain.album_gain.present && !default_gain.album_peak.present,
    "shared replay gain defaults");
constexpr mc_audio_buffer_view default_audio_buffer = MC_AUDIO_BUFFER_VIEW_DEFAULT;
static_assert(default_audio_buffer.format.struct_size == sizeof(mc_audio_format), "nested format size");

/* Verify counted string/byte copies, required capacities, preserved short buffers, and invalid lengths. */
extern "C" mc_result MC_CALL check_string_view(mc_string_view view) {
    using musik::core::ffi::copy_bytes;
    using musik::core::ffi::copy_string;
    size_t required = 0;
    char text[] = { 'x', 'x', 'x' };
    const uint8_t data[] = { 0, 255 };
    const mc_byte_view bytes = { data, sizeof(data) };
    uint8_t output[] = { 42, 42, 42 };

    /* Capacity includes the string terminator. A short buffer must be left
       untouched so callers can query/retry without observing partial output. */
    if (copy_string(view, nullptr, 0, &required) != MC_OK || required != sizeof(text) ||
        copy_string(view, text, sizeof(text) - 1, &required) != MC_ERROR_BUFFER_TOO_SMALL ||
        required != sizeof(text) || text[0] != 'x' || text[1] != 'x' || text[2] != 'x' ||
        copy_string(view, text, sizeof(text), &required) != MC_OK ||
        text[0] != 'm' || text[1] != 'c' || text[2] != '\0' ||
        copy_string({ nullptr, 0 }, text, sizeof(text), &required) != MC_OK ||
        required != 1 || text[0] != '\0') {
        return MC_ERROR_INTERNAL;
    }
    /* Binary slices have no terminator and may contain zero bytes. Impossible
       string lengths must be rejected before overflow or pointer traversal. */
    if (copy_bytes(bytes, output, sizeof(output), &required) != MC_OK ||
        required != sizeof(data) || output[0] != 0 || output[1] != 255 || output[2] != 42 ||
        copy_string({ nullptr, 1 }, nullptr, 0, &required) != MC_ERROR_INVALID_ARGUMENT ||
        copy_string({ view.data, SIZE_MAX }, nullptr, 0, &required) != MC_ERROR_INVALID_ARGUMENT) {
        return MC_ERROR_INTERNAL;
    }
    return MC_OK;
}

/* Verify default sizing and prefix-field detection without overflow or access to omitted fields. */
extern "C" int MC_CALL check_sized_structures(void) {
    using musik::core::ffi::has_field;
    using musik::core::ffi::init_sized;
    struct Options {
        uint32_t struct_size;
        uint32_t flags;
        uint32_t added;
    };
    const auto current = init_sized<Options>();
    const auto old_size = static_cast<uint32_t>(offsetof(Options, added));
    return current.struct_size == sizeof(Options) && current.flags == 0 && current.added == 0 &&
        has_field(old_size, offsetof(Options, flags), sizeof(current.flags)) &&
        !has_field(old_size, offsetof(Options, added), sizeof(current.added)) &&
        has_field(current.struct_size, offsetof(Options, added), sizeof(current.added)) &&
        !has_field(current.struct_size, SIZE_MAX, 1);
}
