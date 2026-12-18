#include <musikcore/abi.h>
#include <musikcore/equalizer.h>
#include <musikcore/indexer.h>
#include <musikcore/library.h>
#include <musikcore/media.h>
#include <musikcore/playback.h>
#include <musikcore/player.h>
#include <musikcore/plugin/audio.h>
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
    sizeof(mc_replay_gain_values) == 32 && offsetof(mc_replay_gain_values, track_gain) == 0 &&
    offsetof(mc_replay_gain_values, album_peak) == 24, "shared replay gain layout");
_Static_assert(sizeof(mc_audio_format) == 12, "audio format layout");
_Static_assert(offsetof(mc_audio_format, channel_layout) == 8, "channel layout offset");
_Static_assert(offsetof(mc_audio_buffer_view, data) == 0, "buffer data offset");
_Static_assert(offsetof(mc_audio_buffer_view, frame_capacity) ==
    offsetof(mc_audio_buffer_view, frame_count) + sizeof(size_t), "buffer frame layout");

/* bindings read the event tag and active union member at fixed offsets. */
#define CHECK_EVENT_LAYOUT(record, bytes)                                                                              \
    _Static_assert(offsetof(record, struct_size) == 0 && offsetof(record, type) == 4 &&                                \
            offsetof(record, payload) == 8 && sizeof(record) == 8 + (bytes),                                           \
        #record " layout")
CHECK_EVENT_LAYOUT(mc_library_event, 8);
CHECK_EVENT_LAYOUT(mc_equalizer_event, 8);
CHECK_EVENT_LAYOUT(mc_playback_event, 8);
CHECK_EVENT_LAYOUT(mc_play_queue_event, 8);
CHECK_EVENT_LAYOUT(mc_indexer_event, 8);
CHECK_EVENT_LAYOUT(mc_playlist_event, 8);
CHECK_EVENT_LAYOUT(mc_remote_session_event, 8);
CHECK_EVENT_LAYOUT(mc_player_event, sizeof(mc_player_snapshot));
#undef CHECK_EVENT_LAYOUT

_Static_assert(offsetof(mc_media_encoder_options, bitrate_kbps) == 16, "embedded audio format layout");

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
    const mc_playback_event playback = MC_PLAYBACK_EVENT_DEFAULT;
    const mc_play_queue_event queue = MC_PLAY_QUEUE_EVENT_DEFAULT;
    const mc_equalizer_event equalizer = MC_EQUALIZER_EVENT_DEFAULT;
    if (playback.struct_size != sizeof(playback) || playback.type != MC_PLAYBACK_CHANGED_TRACK ||
        queue.struct_size != sizeof(queue) || queue.type != MC_PLAY_QUEUE_CHANGED ||
        equalizer.struct_size != sizeof(equalizer) || equalizer.type != MC_EQUALIZER_CHANGED)
    {
        fputs("playback event defaults failed\n", stderr);
        return 1;
    }

    const mc_library_event event = MC_LIBRARY_EVENT_DEFAULT;
    const mc_indexer_event indexer = MC_INDEXER_EVENT_DEFAULT;
    const mc_playlist_event playlist_event = MC_PLAYLIST_EVENT_DEFAULT;
    const mc_remote_session_event remote = MC_REMOTE_SESSION_EVENT_DEFAULT;
    const mc_player_event player = MC_PLAYER_EVENT_DEFAULT;
    if (event.struct_size != sizeof(event) || event.type != MC_LIBRARY_CHANGED || event.payload.selection_changed ||
        indexer.struct_size != sizeof(indexer) || indexer.type != MC_INDEXER_STARTED || indexer.payload.updates ||
        playlist_event.struct_size != sizeof(playlist_event) || playlist_event.type != MC_PLAYLIST_CONTENTS_CHANGED ||
        playlist_event.payload.playlist_id || remote.struct_size != sizeof(remote) ||
        remote.type != MC_REMOTE_SESSION_STATE_CHANGED || remote.payload.state != MC_REMOTE_DISCONNECTED ||
        player.struct_size != sizeof(player) || player.type != MC_PLAYER_STATE_CHANGED ||
        player.payload.snapshot.volume != 1 || player.payload.snapshot.duration != -1)
    {
        fputs("event defaults failed\n", stderr);
        return 1;
    }

    const mc_media_stream_info media_info = MC_MEDIA_STREAM_INFO_DEFAULT;
    const mc_media_pcm_view media_pcm = MC_MEDIA_PCM_VIEW_DEFAULT;
    const mc_media_encoder_options media_encoder = MC_MEDIA_ENCODER_OPTIONS_DEFAULT;
    if (media_info.flags || media_info.length_bytes ||
        media_info.uri || media_info.content_type || media_info.extension ||
        media_pcm.data || media_pcm.frame_count ||
        media_pcm.format.channels ||
        media_encoder.struct_size != sizeof(media_encoder) || media_encoder.bitrate_kbps != MC_MEDIA_DEFAULT_BITRATE_KBPS ||
        media_encoder.format.sample_rate)
    {
        fputs("media defaults failed\n", stderr);
        return 1;
    }
    const char data[] = { 'm', 'c' };
    const mc_string_view view = { data, sizeof(data) };
    const mc_library_scope scope = MC_LIBRARY_SCOPE_DEFAULT;
    const mc_library_source_filter sources = MC_LIBRARY_SOURCE_FILTER_DEFAULT;
    const mc_playlist_create_options playlist = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
    if (scope.struct_size != sizeof(scope) || scope.sources || sources.ids ||
        sources.count || playlist.name ||
        playlist.ownership != MC_PLAYLIST_GLOBAL || playlist.source_id)
    {
        fputs("library scope and playlist defaults failed\n", stderr);
        return 1;
    }
    const mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
    const mc_audio_buffer_view buffer = MC_AUDIO_BUFFER_VIEW_DEFAULT;
    if (format.sample_rate || format.channels ||
        format.channel_layout || buffer.data || buffer.frame_count || buffer.frame_capacity ||
        buffer.format.sample_rate ||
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
