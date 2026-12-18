#ifndef MUSIKCORE_MEDIA_HPP
#define MUSIKCORE_MEDIA_HPP

#include <musikcore/context.hpp>
#include <musikcore/media.h>
#include <exception>
#include <string_view>
#include <utility>

namespace musik { namespace core { namespace api {

    /** @addtogroup cpp_media
     * @{
     */

    /**
     * Owns decoded samples independently of the decoder and context. Noncopyable; moves transfer
     * ownership and empty the source. Keep this object alive while using its samples.
     */
    class MediaPcm {
    public:
        MediaPcm() noexcept = default;
        MediaPcm(const MediaPcm& other) = delete;
        MediaPcm(MediaPcm&& other) noexcept
        : pcm(std::exchange(other.pcm, nullptr)) {}
        ~MediaPcm() { mc_media_pcm_destroy(&this->pcm); }

        MediaPcm& operator=(const MediaPcm& other) = delete;
        MediaPcm& operator=(MediaPcm&& other) noexcept {
            if (this != &other) {
                mc_media_pcm_destroy(&this->pcm);
                this->pcm = std::exchange(other.pcm, nullptr);
            }
            return *this;
        }

        /**
         * Access the sample data while this object owns the block.
         * @thread_any
         */
        mc_media_pcm_view View() const {
            mc_media_pcm_view result = MC_MEDIA_PCM_VIEW_DEFAULT;
            const auto status = mc_media_pcm_get_view(this->pcm, &result);
            if (status != MC_OK) {
                throw Error(status);
            }
            return result;
        }
        /**
         * Return true if this block contains a PCM handle.
         * @thread_any
         */
        explicit operator bool() const noexcept { return this->pcm != nullptr; }

    private:
        friend class MediaDecoder;
        explicit MediaPcm(mc_media_pcm* owned) noexcept
        : pcm(owned) {}

        mc_media_pcm* pcm = nullptr;
    };

    /**
     * Owns one byte stream. Noncopyable; moves empty the source. Share the stream with the thread
     * responsible for cancellation before calling Open(). Wait for all calls to finish before destruction.
     */
    class MediaStream {
    public:
        MediaStream() noexcept = default;
        /**
         * Create a stream for the URI. Call Open() before reading or writing. Throws Error on
         * failure.
         * @thread_any
         */
        MediaStream(Context& context, std::string_view uri, mc_media_open_flags flags = MC_MEDIA_OPEN_READ) {
            const auto status =
                mc_media_stream_create(context.Get(), detail::checkedString(uri).c_str(), flags, &this->stream, nullptr);
            if (status != MC_OK) {
                throw Error(status);
            }
        }
        MediaStream(const MediaStream& other) = delete;
        MediaStream(MediaStream&& other) noexcept
        : stream(std::exchange(other.stream, nullptr)) {}
        ~MediaStream() {
            mc_media_stream_destroy(&this->stream);
            if (this->stream) {
                std::terminate();
            }
        }

        MediaStream& operator=(const MediaStream& other) = delete;
        MediaStream& operator=(MediaStream&& other) {
            if (this != &other) {
                const auto status = this->Close();
                if (status != MC_OK) {
                    throw Error(status);
                }
                this->stream = std::exchange(other.stream, nullptr);
            }
            return *this;
        }

        /**
         * Open the resource. Call once before reading or writing.
         * @thread_any
         */
        mc_result Open(mc_error** error = nullptr) { return mc_media_stream_open(this->stream, error); }

        /**
         * Request cancellation from another thread. Wait for the active operation before closing.
         * @thread_any
         */
        mc_result Interrupt() { return mc_media_stream_interrupt(this->stream); }

        /**
         * Read bytes and report the count. The final read can still return data.
         * @thread_any
         */
        mc_result Read(
            void* data, size_t capacity, size_t& count, mc_media_read_state& state, mc_error** error = nullptr) {
            return mc_media_stream_read(this->stream, data, capacity, &count, &state, error);
        }

        /**
         * Write bytes and advance by the reported count, including on a partial write.
         * @thread_any
         */
        mc_result Write(const void* data, size_t size, size_t& count, mc_error** error = nullptr) {
            return mc_media_stream_write(this->stream, data, size, &count, error);
        }

        /**
         * Move to an absolute byte offset.
         * @thread_any
         */
        mc_result Seek(uint64_t byteOffset, mc_error** error = nullptr) {
            return mc_media_stream_seek(this->stream, byteOffset, error);
        }

        /**
         * Read the current byte offset.
         * @thread_any
         */
        mc_result Tell(uint64_t& byteOffset) const { return mc_media_stream_tell(this->stream, &byteOffset); }

        /**
         * Read stream length, capabilities, and descriptive strings. The strings belong to the
         * stream.
         * @thread_any
         */
        mc_media_stream_info Info() const {
            mc_media_stream_info result = MC_MEDIA_STREAM_INFO_DEFAULT;
            const auto status = mc_media_stream_get_info(this->stream, &result);
            if (status != MC_OK) {
                throw Error(status);
            }
            return result;
        }

        /**
         * Release the resource. A busy resource remains open.
         * @thread_any
         */
        mc_result Close() { return mc_media_stream_destroy(&this->stream); }

        /**
         * Access the C handle while this wrapper owns it.
         * @thread_any
         */
        mc_media_stream* Get() noexcept { return this->stream; }

        /**
         * Access the C handle while this wrapper owns it.
         * @thread_any
         */
        const mc_media_stream* Get() const noexcept { return this->stream; }

    private:
        friend class MediaDecoder;
        friend class MediaEncoder;
        mc_media_stream* stream = nullptr;
    };

    /**
     * Owns a decoder and its input. Noncopyable; moves empty the source. The constructor consumes an
     * opened stream only on success; `Open()` may block. Decoded PCM owns its samples. Synchronize
     * destruction with worker use.
     */
    class MediaDecoder {
    public:
        MediaDecoder() noexcept = default;
        /**
         * Take ownership of an open input stream on success. Call Open() before decoding.
         * @thread_any
         */
        explicit MediaDecoder(MediaStream&& input) {
            const auto status = mc_media_decoder_create(&input.stream, &this->decoder, nullptr);
            if (status != MC_OK) {
                throw Error(status);
            }
        }
        MediaDecoder(const MediaDecoder& other) = delete;
        MediaDecoder(MediaDecoder&& other) noexcept
        : decoder(std::exchange(other.decoder, nullptr)) {}
        ~MediaDecoder() {
            mc_media_decoder_destroy(&this->decoder);
            if (this->decoder) {
                std::terminate();
            }
        }

        MediaDecoder& operator=(const MediaDecoder& other) = delete;
        MediaDecoder& operator=(MediaDecoder&& other) {
            if (this != &other) {
                const auto status = this->Close();
                if (status != MC_OK) {
                    throw Error(status);
                }
                this->decoder = std::exchange(other.decoder, nullptr);
            }
            return *this;
        }

        /**
         * Open the resource. Call once before reading or writing.
         * @thread_any
         */
        mc_result Open(mc_error** error = nullptr) { return mc_media_decoder_open(this->decoder, error); }

        /**
         * Request cancellation from another thread. Wait for the active operation before closing.
         * @thread_any
         */
        mc_result Interrupt() { return mc_media_decoder_interrupt(this->decoder); }

        /**
         * Read a block of PCM. Process a nonempty block even when the state is MC_MEDIA_END. Throws
         * Error on failure.
         * @thread_any
         */
        MediaPcm Read(mc_media_read_state& state) {
            mc_media_pcm* result = nullptr;
            const auto status = mc_media_decoder_read(this->decoder, &result, &state, nullptr);
            if (status != MC_OK) {
                throw Error(status);
            }
            return MediaPcm(result);
        }

        /**
         * Seek to the requested time in seconds and report the time reached.
         * @thread_any
         */
        mc_result Seek(double seconds, double& actual, mc_error** error = nullptr) {
            return mc_media_decoder_seek(this->decoder, seconds, &actual, error);
        }

        /**
         * Read duration in seconds. Returns MC_ERROR_UNSUPPORTED if unknown.
         * @thread_any
         */
        mc_result Duration(double& seconds) const { return mc_media_decoder_get_duration(this->decoder, &seconds); }

        /**
         * Release the resource. A busy resource remains open.
         * @thread_any
         */
        mc_result Close() { return mc_media_decoder_destroy(&this->decoder); }

        /**
         * Access the C handle while this wrapper owns it.
         * @thread_any
         */
        mc_media_decoder* Get() noexcept { return this->decoder; }

        /**
         * Access the C handle while this wrapper owns it.
         * @thread_any
         */
        const mc_media_decoder* Get() const noexcept { return this->decoder; }

    private:
        mc_media_decoder* decoder = nullptr;
    };

    /**
     * Owns an encoder and its output. Noncopyable; moves empty the source. Construction consumes an
     * opened output only on success. Call `Finish()` to report delayed write/finalization failures;
     * destruction alone aborts encoding. Synchronize destruction with worker use.
     */
    class MediaEncoder {
    public:
        MediaEncoder() noexcept = default;
        /**
         * Take ownership of an open output stream on success. Call Open() before writing.
         * @thread_any
         */
        MediaEncoder(MediaStream&& output, std::string_view format, const mc_media_encoder_options& options) {
            const auto status = mc_media_encoder_create(
                &output.stream, detail::checkedString(format).c_str(), &options, &this->encoder, nullptr);
            if (status != MC_OK) {
                throw Error(status);
            }
        }
        MediaEncoder(const MediaEncoder& other) = delete;
        MediaEncoder(MediaEncoder&& other) noexcept
        : encoder(std::exchange(other.encoder, nullptr)) {}
        ~MediaEncoder() {
            mc_media_encoder_destroy(&this->encoder);
            if (this->encoder) {
                std::terminate();
            }
        }

        MediaEncoder& operator=(const MediaEncoder& other) = delete;
        MediaEncoder& operator=(MediaEncoder&& other) {
            if (this != &other) {
                const auto status = this->Close();
                if (status != MC_OK) {
                    throw Error(status);
                }
                this->encoder = std::exchange(other.encoder, nullptr);
            }
            return *this;
        }

        /**
         * Open the resource. Call once before reading or writing.
         * @thread_any
         */
        mc_result Open(mc_error** error = nullptr) { return mc_media_encoder_open(this->encoder, error); }

        /**
         * Request cancellation from another thread. Wait for the active operation before closing.
         * @thread_any
         */
        mc_result Interrupt() { return mc_media_encoder_interrupt(this->encoder); }

        /**
         * Write a block matching the encoder input format.
         * @thread_any
         */
        mc_result Write(const mc_media_pcm_view& pcm, mc_error** error = nullptr) {
            return mc_media_encoder_write(this->encoder, &pcm, error);
        }

        /**
         * Flush and finalize the output. Check the result for delayed write failures.
         * @thread_any
         */
        mc_result Finish(mc_error** error = nullptr) { return mc_media_encoder_finish(this->encoder, error); }

        /**
         * Release the resource. A busy resource remains open.
         * @thread_any
         */
        mc_result Close() { return mc_media_encoder_destroy(&this->encoder); }

        /**
         * Access the C handle while this wrapper owns it.
         * @thread_any
         */
        mc_media_encoder* Get() noexcept { return this->encoder; }

        /**
         * Access the C handle while this wrapper owns it.
         * @thread_any
         */
        const mc_media_encoder* Get() const noexcept { return this->encoder; }

    private:
        mc_media_encoder* encoder = nullptr;
    };

    /** @} */
} } }
#endif
