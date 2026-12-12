#include <musikcore/abi.h>
#include <musikcore/library.h>
#include <musikcore/media.h>
#include <stdio.h>
#include <float.h>
#include <string.h>

/* Pin C widths/offsets so compiler or platform defaults cannot silently change
   the layout seen by independently compiled consumers. */
_Static_assert((mc_result)-1 < 0, "result signedness");
_Static_assert(sizeof(mc_result) == 4, "result width");
_Static_assert(offsetof(mc_string_view, data) == 0, "string data offset");
_Static_assert(offsetof(mc_byte_view, data) == 0, "byte data offset");
/* all audio views promise a 32-bit binary float representation. */
_Static_assert(sizeof(float) == 4 && FLT_RADIX == 2 && FLT_MANT_DIG == 24 && FLT_MAX_EXP == 128,
    "PCM samples use binary32 float");
_Static_assert(sizeof(mc_replay_gain_value) == 8 && offsetof(mc_replay_gain_value, present) == 4 &&
    sizeof(mc_replay_gain_values) == 36 && offsetof(mc_replay_gain_values, track_gain) == 4 &&
    offsetof(mc_replay_gain_values, album_peak) == 28, "shared replay gain layout");
_Static_assert(sizeof(mc_audio_format) == 16, "audio format layout");
_Static_assert(offsetof(mc_audio_format, channel_layout) == 12, "channel layout offset");
_Static_assert(offsetof(mc_audio_buffer_view, struct_size) == 0, "buffer size offset");
_Static_assert(offsetof(mc_audio_buffer_view, frame_capacity) ==
    offsetof(mc_audio_buffer_view, frame_count) + sizeof(size_t), "buffer frame layout");
/* Encoding must agree across C consumers and the library before negotiation. */
_Static_assert(MC_ABI_VERSION_ENCODE(1, 2) == UINT32_C(0x00010002), "version encoding");
_Static_assert(MC_ABI_VERSION_MAJOR(UINT32_C(0xabcd1234)) == UINT16_C(0xabcd), "major version");
_Static_assert(MC_ABI_VERSION_MINOR(UINT32_C(0xabcd1234)) == UINT16_C(0x1234), "minor version");

mc_result MC_CALL check_string_view(mc_string_view view);
int MC_CALL check_sized_structures(void);
mc_result MC_CALL check_error_operation(int mode, mc_error **error);
int MC_CALL check_completion_errors(void);

/* Verify error ownership, exception translation, allocation fallback, and null/double-destroy behavior
   from C. */
static int check_errors(void) {
    mc_error *error;
    /* Error detail is optional, but the status must remain authoritative when
       callers omit the slot or allocation prevents creating an error object. */
    if (check_error_operation(0, &error) != MC_OK || error) return 0;
    if (check_error_operation(1, NULL) != MC_ERROR_NOT_FOUND) return 0;

    /* The message must remain owned by the error after the producing C++
       temporary is gone; compare by counted bytes across the language boundary. */
    mc_result result = check_error_operation(1, &error);
    const char expected[] = "Input is missing";
    const mc_string_view message = mc_error_get_message(error);
    const int valid_message = result == MC_ERROR_NOT_FOUND &&
        mc_error_get_code(error) == MC_ERROR_NOT_FOUND &&
        message.length == sizeof(expected) - 1 && message.data &&
        memcmp(message.data, expected, message.length) == 0;
    mc_error_destroy(&error);
    if (!valid_message || error) return 0;

    /* OOM must not trigger another failing diagnostic allocation, and failure
       to allocate ordinary details must not replace the original error code. */
    if (check_error_operation(2, &error) != MC_ERROR_INTERNAL || error) return 0;
    result = check_error_operation(4, &error);
    const int allocation_fallback = result == MC_ERROR_NOT_FOUND && !error;
    mc_error_destroy(&error);
    if (!allocation_fallback) return 0;

    /* An unrecognized C++ exception still needs a C status and a safely
       destroyable error; repeated/null destroy calls must remain harmless. */
    result = check_error_operation(3, &error);
    const int translated = result == MC_ERROR_INTERNAL &&
        mc_error_get_code(error) == MC_ERROR_INTERNAL;
    mc_error_destroy(&error);
    mc_error_destroy(&error);
    mc_error_destroy(NULL);
    const mc_string_view empty = mc_error_get_message(NULL);
    return translated && !error && mc_error_get_code(NULL) == MC_ERROR_INVALID_ARGUMENT &&
        !empty.data && !empty.length;
}

/* Verify C layouts/defaults/version encoding and invoke the cross-language primitive contract cases. */
int main(void) {
    const mc_media_stream_info media_info = MC_MEDIA_STREAM_INFO_DEFAULT;
    const mc_media_pcm_view media_pcm = MC_MEDIA_PCM_VIEW_DEFAULT;
    const mc_media_encoder_options media_encoder = MC_MEDIA_ENCODER_OPTIONS_DEFAULT;
    if (media_info.struct_size != sizeof(media_info) || media_info.flags || media_info.length_bytes ||
        media_info.uri.data || media_info.uri.length || media_info.content_type.data || media_info.extension.data ||
        media_pcm.struct_size != sizeof(media_pcm) || media_pcm.data || media_pcm.frame_count ||
        media_pcm.format.struct_size != sizeof(mc_audio_format) || media_pcm.format.channels ||
        media_encoder.struct_size != sizeof(media_encoder) || media_encoder.bitrate_kbps != MC_MEDIA_DEFAULT_BITRATE_KBPS ||
        media_encoder.format.struct_size != sizeof(mc_audio_format) || media_encoder.format.sample_rate)
    {
        fputs("media defaults failed\n", stderr);
        return 1;
    }
    const char data[] = { 'm', 'c' };
    const mc_string_view view = { data, sizeof(data) };
    const mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
    const mc_library_source_filter sources = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
    const mc_playlist_create_options playlist = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
    if (scope.struct_size != sizeof(scope) || scope.sources || sources.struct_size != sizeof(sources) || sources.ids ||
        sources.count || playlist.struct_size != sizeof(playlist) || playlist.name.data || playlist.name.length ||
        playlist.ownership != MC_PLAYLIST_GLOBAL || playlist.source_id)
    {
        fputs("library scope and playlist defaults failed\n", stderr);
        return 1;
    }
    const mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
    const mc_audio_buffer_view buffer = MC_AUDIO_BUFFER_VIEW_DEFAULT;
    if (format.struct_size != sizeof(format) || format.sample_rate || format.channels ||
        format.channel_layout || buffer.struct_size != sizeof(buffer) ||
        buffer.data || buffer.frame_count || buffer.frame_capacity ||
        buffer.format.struct_size != sizeof(buffer.format) || buffer.format.sample_rate ||
        buffer.format.channels || buffer.format.channel_layout) {
        fputs("audio defaults failed\n", stderr);
        return 1;
    }

    if (mc_abi_version() != MC_ABI_VERSION) {
        fputs("ABI version mismatch\n", stderr);
        return 1;
    }
    if (check_string_view(view) != MC_OK) {
        fputs("caller-buffer contract failed\n", stderr);
        return 1;
    }
    if (!check_sized_structures()) {
        fputs("sized-structure contract failed\n", stderr);
        return 1;
    }
    if (!check_errors()) {
        fputs("error ownership or translation contract failed\n", stderr);
        return 1;
    }
    if (!check_completion_errors()) {
        fputs("asynchronous error context failed\n", stderr);
        return 1;
    }
    return 0;
}
