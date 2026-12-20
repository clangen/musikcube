#ifndef MUSIKCORE_MEDIA_H
#define MUSIKCORE_MEDIA_H

#include <musikcore/context.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @addtogroup c_media
 * @{
 */

/** A byte stream for a file or URI. Opening the stream can block. */
typedef struct mc_media_stream mc_media_stream;

/** An audio decoder that owns its input stream. */
typedef struct mc_media_decoder mc_media_decoder;

/** An audio encoder that owns its output stream. */
typedef struct mc_media_encoder mc_media_encoder;

/** Decoded audio samples owned by the caller. */
typedef struct mc_media_pcm mc_media_pcm;

/** Combine these flags to select the operations allowed on a stream. */
typedef uint32_t mc_media_open_flags;

/** @ingroup c_media */
enum {
    MC_MEDIA_OPEN_READ = 1u, /**< Open for reading. */
    MC_MEDIA_OPEN_WRITE = 2u, /**< Open for writing. */
    MC_MEDIA_OPEN_CREATE = 4u, /**< Create the resource if it is missing. */
    MC_MEDIA_OPEN_TRUNCATE = 8u, /**< Discard existing contents when opening. */
    MC_MEDIA_OPEN_APPEND = 16u /**< Append writes to the end. */
};

/** @ingroup c_media */
enum {
    MC_MEDIA_READABLE = 1u, /**< The stream supports reads. */
    MC_MEDIA_WRITABLE = 2u, /**< The stream supports writes. */
    MC_MEDIA_SEEKABLE = 4u, /**< The stream supports seeking. */
    MC_MEDIA_LENGTH_KNOWN = 8u, /**< The stream length is available. */
    MC_MEDIA_CAN_PREFETCH = 16u /**< The stream supports prefetching. */
};

/** Indicates whether the media reader has reached the end. @ingroup c_media */
typedef enum mc_media_read_state MC_ENUM_BASE {
    MC_MEDIA_MORE = 0, /**< Read again for more data. */
    MC_MEDIA_END = 1 /**< This is the final read. It may still contain data. */
} mc_media_read_state;
MC_CHECK_ENUM(mc_media_read_state);

/** Describes an opened stream without exposing provider-owned storage. */
typedef struct mc_media_stream_info {
    /** MC_MEDIA_READABLE and related capability bits; default zero. */
    uint32_t flags;
    /** Total bytes when MC_MEDIA_LENGTH_KNOWN is set; default zero. */
    uint64_t length_bytes;
    /** NUL-terminated UTF-8 URI. It may contain credentials and stays valid until the stream is destroyed. */
    const char* uri;
    /** MIME type until handle destruction; empty means unknown. */
    const char* content_type;
    /** Extension without a dot until handle destruction; empty means unknown. */
    const char* extension;
} mc_media_stream_info;
#define MC_MEDIA_STREAM_INFO_DEFAULT { 0, 0, NULL, NULL, NULL }

/** Read-only interleaved float32 audio; a view does not own its samples. */
typedef struct mc_media_pcm_view {
    /** Frame_count * format.channels samples, valid while the samples are in use. */
    const float* data;
    /** Complete interleaved frames, not individual samples; default zero. */
    size_t frame_count;
    /** Sample rate in Hz, channel count and layout; default unset. */
    mc_audio_format format;
} mc_media_pcm_view;
#define MC_MEDIA_PCM_VIEW_DEFAULT { NULL, 0, MC_AUDIO_FORMAT_DEFAULT }

/** @ingroup c_media */
enum {
    MC_MEDIA_DEFAULT_BITRATE_KBPS = 128u /**< Default encoder bitrate in kilobits per second. */
};

/** Fixes an encoder's input format and compression rate before opening it. */
typedef struct mc_media_encoder_options {
    /** Available bytes; initialize with MC_MEDIA_ENCODER_OPTIONS_DEFAULT. */
    uint32_t struct_size;
    /** Required positive sample rate in Hz and channel count; default unset. */
    mc_audio_format format;
    /** Positive target kilobits per second; default 128. Lossless codecs may ignore it. */
    uint32_t bitrate_kbps;
} mc_media_encoder_options;
#define MC_MEDIA_ENCODER_OPTIONS_DEFAULT \
    { sizeof(mc_media_encoder_options), MC_AUDIO_FORMAT_DEFAULT, MC_MEDIA_DEFAULT_BITRATE_KBPS }

/**
 * Selects a provider without I/O and copies uri. Accepts a nonempty UTF-8 path or provider URI, with
 * no embedded NUL. Create/truncate/append require write; append and truncate are mutually exclusive.
 * Output slots must be empty. Optional error slots must be empty and receive owned mc_error
 * diagnostics.
 * @owner_caller{Returned handle, release with mc_media_stream_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_create(
    mc_context* context, const char* uri, mc_media_open_flags flags, mc_media_stream** out_stream, mc_error** error);

/**
 * Open the resource. An open attempt can only be made once, even if it fails. Share the handle with
 * the thread responsible for cancellation before starting a blocking open.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_open(mc_media_stream* stream, mc_error** error);

/**
 * Request cancellation, including during a blocking operation. Further ordinary operations return
 * MC_ERROR_CANCELLED. Wait for active calls to return before releasing the handle.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_interrupt(mc_media_stream* stream);

/**
 * Read the capabilities, length, URI, and content type of an open stream. Initialize info with
 * MC_MEDIA_STREAM_INFO_DEFAULT.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_get_info(const mc_media_stream* stream, mc_media_stream_info* info);

/**
 * EOF may accompany the final bytes. Positive reads make progress, reach EOF, or fail. Transferred
 * bytes are reported even on I/O failure; zero capacity is valid.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_read(mc_media_stream* stream, void* data, size_t capacity_bytes,
    size_t* read_bytes, mc_media_read_state* state, mc_error** error);

/**
 * Partial writes are reported even on failure. Callers must advance by written_bytes.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_write(
    mc_media_stream* stream, const void* data, size_t size_bytes, size_t* written_bytes, mc_error** error);

/**
 * Move to an absolute byte offset in a seekable stream.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_seek(mc_media_stream* stream, uint64_t byte_offset, mc_error** error);

/**
 * Read the current byte offset in the stream.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_tell(const mc_media_stream* stream, uint64_t* byte_offset);

/**
 * Close the stream and clear the handle. MC_ERROR_BUSY leaves the handle intact
 * for retry. If the provider reports busy while closing, musikcore releases the
 * stream and returns MC_ERROR_IO. Other close failures also clear the handle.
 * All destroy functions accept null slots.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_stream_destroy(mc_media_stream** stream);

/**
 * Create a decoder for an open, readable stream. On success the decoder takes ownership and clears
 * the input handle. On failure the caller keeps the stream.
 * @owner_caller{Returned handle, release with mc_media_decoder_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_decoder_create(
    mc_media_stream** input, mc_media_decoder** out_decoder, mc_error** error);

/**
 * Open the decoder before reading audio or seeking.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_decoder_open(mc_media_decoder* decoder, mc_error** error);

/**
 * Request cancellation, including during a blocking operation. Further ordinary operations return
 * MC_ERROR_CANCELLED. Wait for active calls to return before releasing the handle.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_decoder_interrupt(mc_media_decoder* decoder);

/**
 * Returns owned PCM or NULL for an empty final block. END can accompany PCM. PCM remains valid
 * across further reads and context shutdown.
 * @owner_caller{Returned handle, release with mc_media_pcm_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_decoder_read(
    mc_media_decoder* decoder, mc_media_pcm** out_pcm, mc_media_read_state* state, mc_error** error);

/**
 * Finite nonnegative seconds; actual_seconds reports codec seek granularity.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_decoder_seek(
    mc_media_decoder* decoder, double seconds, double* actual_seconds, mc_error** error);

/**
 * Duration in seconds; UNSUPPORTED when unknown.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_decoder_get_duration(const mc_media_decoder* decoder, double* seconds);

/**
 * Release the decoder and its input stream. MC_ERROR_BUSY keeps the handle
 * for retry. Input close failures follow mc_media_stream_destroy().
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_decoder_destroy(mc_media_decoder** decoder);

/**
 * View samples remain valid until this owned PCM handle is destroyed.
 * @lifetime_owner{Sample data, until mc_media_pcm_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_pcm_get_view(const mc_media_pcm* pcm, mc_media_pcm_view* view);

/**
 * Release the sample storage and clear the handle. Any views into it expire.
 * @thread_any
 */
MC_API void MC_CALL mc_media_pcm_destroy(mc_media_pcm** pcm);

/**
 * Create an encoder by extension or MIME type. On success it takes ownership of the open, writable
 * stream and clears the output stream handle. On failure the caller keeps the stream.
 * @owner_caller{Returned handle, release with mc_media_encoder_destroy()}
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_encoder_create(mc_media_stream** output, const char* format,
    const mc_media_encoder_options* options, mc_media_encoder** out_encoder, mc_error** error);

/**
 * Open the encoder before writing PCM.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_encoder_open(mc_media_encoder* encoder, mc_error** error);

/**
 * Request cancellation, including during a blocking operation. Further ordinary operations return
 * MC_ERROR_CANCELLED. Wait for active calls to return before releasing the handle.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_encoder_interrupt(mc_media_encoder* encoder);

/**
 * Write PCM with the same format used to create the encoder. Keep the input samples alive until this
 * call returns. After a failed write, finish or destroy the encoder.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_encoder_write(
    mc_media_encoder* encoder, const mc_media_pcm_view* pcm, mc_error** error);

/**
 * Flush once, finalize, destroy the codec, then close output. Reports the first failure and releases
 * resources even on failure. Repeat calls return that result. Destroy without finish aborts output
 * without flushing/finalizing the codec.
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_encoder_finish(mc_media_encoder* encoder, mc_error** error);

/**
 * Release the encoder and its output stream. Call mc_media_encoder_finish() first to write the end
 * of the encoded file. MC_ERROR_BUSY keeps the handle for retry. Output close
 * failures follow mc_media_stream_destroy().
 * @thread_any
 */
MC_API mc_result MC_CALL mc_media_encoder_destroy(mc_media_encoder** encoder);

/** @} */

#ifdef __cplusplus
}
#endif
#endif
