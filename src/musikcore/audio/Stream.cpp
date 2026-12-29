//////////////////////////////////////////////////////////////////////////////
//
// Copyright (c) 2004-2023 musikcube team
//
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
//    * Redistributions of source code must retain the above copyright notice,
//      this list of conditions and the following disclaimer.
//
//    * Redistributions in binary form must reproduce the above copyright
//      notice, this list of conditions and the following disclaimer in the
//      documentation and/or other materials provided with the distribution.
//
//    * Neither the name of the author nor the names of other contributors may
//      be used to endorse or promote products derived from this software
//      without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT OWNER OR CONTRIBUTORS BE
// LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR
// CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF
// SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN
// CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
// ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE
// POSSIBILITY OF SUCH DAMAGE.
//
//////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"

#include "Stream.h"
#include <musikcore/common/Contract.h>
#include <musikcore/audio/PlaybackMath.h>
#include "Dsp.h"
#include <musikcore/api-impl/plugin/PluginRuntime.h>
#include <musikcore/api-impl/plugin/AudioScratchBuffers.h>
#include <climits>
#include <musikcore/debug.h>

using namespace musik::core::audio;
using namespace musik::core::sdk;
namespace scratchBuffers = musik::core::ffi::audio_scratch_buffers;

static std::string TAG = "Stream";

static constexpr int MinimumBufferCount = 30;
static constexpr int StartupBufferDivisor = 4;

Stream::Stream(int samplesPerChannel, double bufferLengthSeconds, StreamFlags options)
: decoderSampleRate(0)
, decoderChannels(0)
, decoderSampleOffset(0)
, decoderSamplesRemain(0)
, decoderPosition(0)
, options(options)
, samplesPerChannel(samplesPerChannel)
, bufferCount(0)
, done(false)
, bufferLengthSeconds(bufferLengthSeconds)
, capabilities(0)
, rawBuffer(nullptr) {
    if (((int) this->options & (int) StreamFlags::NoDSP) == 0) {
        this->dsps = musik::core::plugin::CreateDsps();
    }
}

Stream::~Stream() {
    if (this->reader.joinable()) {
        this->Interrupt();
        this->WaitForReadAhead();
    }
    delete[] this->rawBuffer;
    if (this->decoder.instance) {
        this->decoder.api->destroy(this->decoder.instance);
    }
    if (this->dataStream.instance) {
        this->dataStream.api->destroy(this->dataStream.instance);
    }
    const auto& buffers = scratchBuffers::Host();
    buffers.destroy(buffers.context, &this->scratch);

    for (Buffer* buffer : this->recycledBuffers) {
        delete buffer;
    }

    for (Buffer* buffer : this->filledBuffers) {
        delete buffer;
    }
}

Stream::Shared Stream::Create(int samplesPerChannel, double bufferLengthSeconds, StreamFlags options) {
    return Stream::Shared(new Stream(samplesPerChannel, bufferLengthSeconds, options));
}

void Stream::SetSeekPending(bool pending) {
    {
        std::lock_guard lock(this->sourceMutex);
        this->seekPending = pending;
    }
    this->changed.notify_all();

    /* the player publishes Buffered only after both handles are stable. */
    const auto* api = this->dataStream.api;
    if (api && api->struct_size >= offsetof(mc_stream_vtable, set_seek_pending) + sizeof(api->set_seek_pending) &&
        api->set_seek_pending)
    {
        api->set_seek_pending(this->dataStream.instance, pending);
    }
}

double Stream::SetPosition(double requestedSeconds) {
    musik::contract::Assert(!this->reader.joinable(), "cannot seek while the decoder is reading ahead");
    double actualSeconds = -1;
    if (!this->decoder.instance ||
        this->decoder.api->seek(this->decoder.instance, requestedSeconds, &actualSeconds, nullptr) != MC_OK ||
        !std::isfinite(actualSeconds) || actualSeconds < 0)
    {
        return -1;
    }
    const auto samplePosition = actualSeconds * this->decoderSampleRate * this->decoderChannels;
    if (samplePosition >= static_cast<double>(UINT64_MAX)) {
        return -1;
    }
    this->decoderPosition = static_cast<uint64_t>(samplePosition);

    /* a successful seek invalidates the old decoder remainder and EOF,
    as well as the slices already waiting in the playback pool. */
    this->decoderSamplesRemain = 0;
    this->decoderSampleOffset = 0;
    this->decoderEnded = false;
    this->decodeStatus = MC_OK;
    this->done = false;

    auto it = this->filledBuffers.begin();
    while (it != this->filledBuffers.end()) {
        this->recycledBuffers.push_back(*it);
        ++it;
    }

    this->filledBuffers.clear();

    return actualSeconds;
}

double Stream::GetDuration() {
    double seconds;
    if (this->decoder.instance && this->decoder.api->get_duration(this->decoder.instance, &seconds) == MC_OK &&
        std::isfinite(seconds) && seconds >= 0)
    {
        return seconds;
    }
    return -1;
}

int Stream::GetCapabilities() {
    return this->capabilities;
}

bool Stream::GetInitialFormat(mc_audio_format& format) const {
    format = MC_AUDIO_FORMAT_DEFAULT;
    if (this->decoder.instance &&
        this->decoder.api->struct_size >= offsetof(mc_decoder_vtable, get_format) + sizeof(this->decoder.api->get_format) &&
        this->decoder.api->get_format &&
        this->decoder.api->get_format(this->decoder.instance, &format) == MC_OK &&
        format.sample_rate && format.channels)
    {
        return true;
    }
    if (this->filledBuffers.empty()) {
        return false;
    }
    const auto& first = *this->filledBuffers.front();
    format = MC_AUDIO_FORMAT_DEFAULT;
    format.sample_rate = first.SampleRate();
    format.channels = first.Channels();
    return true;
}

bool Stream::OpenStream(std::string uri, Output* output) {
    return this->OpenDecoder(std::move(uri), output) && this->Prebuffer();
}

bool Stream::OpenDecoder(std::string uri, Output* output) {
    const auto& media = musik::core::plugin::Media();
    const char* path = uri.c_str();
    const auto failed = [](const char* operation, mc_result status) {
        if (status != MC_ERROR_CANCELLED) {
            musik::debug::error(TAG, std::string(operation) + " failed (status " + std::to_string(status) + ")");
        }
        return false;
    };
    mc_stream source = MC_STREAM_DEFAULT;
    auto status = media.create_stream(media.context, path, &source, nullptr);
    if (status != MC_OK) {
        return failed("stream creation", status);
    }

    /* publish each handle before calling into the provider. Stop can now wake
    a blocked open/read. the worker owns both handles until Stream destruction. */
    {
        std::lock_guard lock(this->sourceMutex);
        this->dataStream = source;
        if (this->interruptRequested) {
            return false;
        }
    }
    status = source.api->open(source.instance, path, MC_STREAM_OPEN_READ, nullptr);
    if (status != MC_OK) {
        return failed("stream open", status);
    }
    mc_decoder codec = MC_DECODER_DEFAULT;
    status = media.create_decoder(media.context, &this->dataStream, &codec, nullptr);
    if (status != MC_OK) {
        return failed("decoder creation", status);
    }
    {
        std::lock_guard lock(this->sourceMutex);
        this->decoder = codec;
        if (this->interruptRequested) {
            return false;
        }
    }
    status = codec.api->open(codec.instance, &this->dataStream, nullptr);
    if (status != MC_OK) {
        return failed("decoder open", status);
    }

    const auto rate = output ? output->GetDefaultSampleRate() : 0;
    if (rate > 0) {
        codec.api->set_preferred_sample_rate(codec.instance, rate);
    }
    const auto& buffers = scratchBuffers::Host();
    /* scratch starts empty. the decoder supplies the track format when it
    publishes its first block. */
    const mc_audio_format initial {
        .sample_rate = 44100,
        .channels = 2,
        .channel_layout = 0,
    };
    status = buffers.create(buffers.context, &initial, 0, &this->scratch, nullptr);
    if (status != MC_OK) {
        return failed("decoder buffer creation", status);
    }
    mc_stream_info info = MC_STREAM_INFO_DEFAULT;
    status = source.api->get_info(source.instance, &info);
    if (status != MC_OK) {
        return failed("stream information", status);
    }
    if (info.flags & MC_STREAM_CAN_PREFETCH) {
        this->capabilities |= (int) Capability::Prebuffer;
    }
    return true;
}

bool Stream::Prebuffer() {
    if (this->capabilities & (int) Capability::Prebuffer) {
        /* the first decode sizes the pool. keep the existing startup
        reserve so playback can begin before the whole pool fills. */
        do {
            if (auto* buffer = this->DecodeBuffer()) {
                this->filledBuffers.push_back(buffer);
            }
        } while (!this->done && this->filledBuffers.size() < this->bufferCount / StartupBufferDivisor);
    }
    if (this->decodeStatus != MC_OK) {
        if (this->decodeStatus != MC_ERROR_CANCELLED) {
            musik::debug::error(TAG, "initial decode failed (status " + std::to_string(this->decodeStatus) + ")");
        }
        return false;
    }
    return true;
}

void Stream::Interrupt() {
    /* a worker can start cancellation just before `RequestStop()`. both
    callers must wait for delivery, even after the reader sees the request. */
    std::call_once(this->deliverInterrupt, [this] {
        mc_stream source;
        mc_decoder codec;
        {
            std::lock_guard lock(this->sourceMutex);
            this->interruptRequested = true;
            source = this->dataStream;
            codec = this->decoder;
        }
        this->changed.notify_all();
        if (source.instance) {
            source.api->interrupt(source.instance);
        }
        if (codec.instance) {
            codec.api->interrupt(codec.instance);
        }
    });
}

void Stream::RecycleBuffer(Buffer* buffer) {
    {
        std::lock_guard lock(this->sourceMutex);
        this->recycledBuffers.push_back(buffer);
    }
    this->changed.notify_one();
}

bool Stream::GetNextBufferFromDecoder() {
    if (this->decoderEnded) {
        return false;
    }
    mc_decode_state state = MC_DECODE_MORE;
    this->decodeStatus = this->decoder.api->decode(this->decoder.instance, this->scratch, &state, nullptr);
    if (this->decodeStatus == MC_OK) {
        const auto& buffers = scratchBuffers::Host();
        this->decodeStatus = buffers.read_block(buffers.context, this->scratch, &this->decoded);
    }
    if (this->decodeStatus != MC_OK) {
        return false;
    }
    this->decoderEnded = state == MC_DECODE_END;
    if (this->decoderEnded && !this->decoded.frame_count) {
        return false;
    }
    const auto& pcm = this->decoded;
    if ((state != MC_DECODE_MORE && state != MC_DECODE_END) || !pcm.data || !pcm.frame_count ||
        !pcm.format.channels || pcm.format.channels > INT_MAX / this->samplesPerChannel ||
        !pcm.format.sample_rate || pcm.format.sample_rate > INT_MAX ||
        pcm.frame_count > static_cast<size_t>(LONG_MAX) / pcm.format.channels)
    {
        this->decodeStatus = MC_ERROR_PLUGIN;
        musik::debug::error(TAG, "decoder returned an invalid PCM block");
        return false;
    }
    if (this->rawBuffer &&
        (this->decoderChannels != pcm.format.channels || this->decoderSampleRate != pcm.format.sample_rate))
    {
        this->decodeStatus = MC_ERROR_PLUGIN;
        musik::debug::error(TAG, "decoder changed PCM format during playback");
        return false;
    }

    if (!this->rawBuffer) {
        this->decoderSampleRate = pcm.format.sample_rate;
        this->decoderChannels = pcm.format.channels;
        this->samplesPerBuffer = this->samplesPerChannel * this->decoderChannels;

        this->bufferCount = pcmBufferCount(this->bufferLengthSeconds, this->decoderSampleRate,
            this->samplesPerChannel, MinimumBufferCount);

        /* allocate playback storage once and recycle fixed slices. decoder
        scratch storage is separate; output releases each slice before reuse. */
        this->rawBuffer = new float[static_cast<size_t>(this->bufferCount) * this->samplesPerBuffer];
        size_t offset = 0;
        for (int i = 0; i < this->bufferCount; i++) {
            auto buffer = new Buffer(this->rawBuffer + offset, this->samplesPerBuffer);
            buffer->SetSampleRate(this->decoderSampleRate);
            buffer->SetChannels(this->decoderChannels);
            this->recycledBuffers.push_back(buffer);
            offset += this->samplesPerBuffer;
        }
    }

    return true;
}

/* startup and analysis decode on the caller. during playback only the
reader touches decoder state, including any remainder in scratch. */
Buffer* Stream::DecodeBuffer() {
    Buffer* target = nullptr;
    long offset = 0;
    do {
        if (!this->decoderSamplesRemain) {
            if (!this->GetNextBufferFromDecoder()) {
                this->done = true;
                break;
            }
            this->decoderSamplesRemain = static_cast<long>(this->decoded.frame_count * this->decoderChannels);
            this->decoderSampleOffset = 0;
        }

        if (!target) {
            std::lock_guard lock(this->sourceMutex);
            musik::contract::Assert(!this->recycledBuffers.empty(), "decoder has no free PCM buffer");
            target = this->recycledBuffers.front();
            this->recycledBuffers.pop_front();
            target->SetSamples(0);
            target->SetPosition(
                static_cast<double>(this->decoderPosition) / this->decoderChannels / this->decoderSampleRate);
        }

        const auto count = std::min(this->decoderSamplesRemain, this->samplesPerBuffer - offset);
        target->Copy(this->decoded.data + this->decoderSampleOffset, count, offset);
        this->decoderPosition += count;
        this->decoderSampleOffset += count;
        this->decoderSamplesRemain -= count;
        offset += count;
    } while (offset < this->samplesPerBuffer);
    return target;
}

void Stream::ReadAhead() {
    std::unique_lock lock(this->sourceMutex);
    while (!this->done) {
        this->changed.wait(lock, [this] {
            return this->interruptRequested || this->seekPending || !this->recycledBuffers.empty();
        });
        if (this->interruptRequested || this->seekPending) {
            break;
        }

        /* the player can consume every finished slice even if the next
        read stalls. never expose a slice while the decoder is filling it. */
        lock.unlock();
        auto* buffer = this->DecodeBuffer();
        lock.lock();
        if (buffer) {
            this->filledBuffers.push_back(buffer);
            this->changed.notify_one();
        }
    }
    this->readerFinished = true;
    this->changed.notify_one();
}

void Stream::WaitForReadAhead() {
    if (this->reader.joinable()) {
        this->reader.join();
    }
}

Buffer* Stream::GetNextPlaybackBuffer() {
    /* start only after the player has read the format and duration. idle
    gapless tracks and library analyzers do not need another worker. */
    if (!this->reader.joinable() && !this->done && this->rawBuffer &&
        (this->capabilities & (int) Capability::Prebuffer))
    {
        this->readerFinished = false;
        this->reader = std::thread(&Stream::ReadAhead, this);
    }
    return this->GetNextProcessedOutputBuffer();
}

Buffer* Stream::TakeBuffer() {
    std::unique_lock lock(this->sourceMutex);
    if (this->reader.joinable()) {
        /* if the device owns the pool, the player must collect completions
        before the reader can get another slice. */
        this->changed.wait(lock, [this] {
            return !this->filledBuffers.empty() || this->recycledBuffers.empty() || this->readerFinished ||
                this->interruptRequested || this->seekPending;
        });
        if (this->interruptRequested || this->seekPending || this->filledBuffers.empty()) {
            if (this->readerFinished) {
                lock.unlock();
                this->WaitForReadAhead();
            }
            return nullptr;
        }
    }

    if (!this->filledBuffers.empty()) {
        auto* buffer = this->filledBuffers.front();
        this->filledBuffers.pop_front();
        return buffer;
    }
    if (this->done || (this->rawBuffer && this->recycledBuffers.empty())) {
        return nullptr;
    }
    lock.unlock();
    return this->DecodeBuffer();
}

Buffer* Stream::GetNextProcessedOutputBuffer() {
    auto* buffer = this->TakeBuffer();
    if (buffer) {
        for (const auto& dsp : this->dsps) {
            const auto status = dsp->Process(*buffer);
            if (status != MC_OK) {
                /* the processor may have changed only part of the block. */
                this->Interrupt();
                this->WaitForReadAhead();
                this->decodeStatus = status;
                this->done = true;
                this->RecycleBuffer(buffer);
                return nullptr;
            }
        }
    }
    return buffer;
}
