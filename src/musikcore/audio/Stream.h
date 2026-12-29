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

#pragma once

#include <musikcore/config.h>
#include <musikcore/plugin/media.h>
#include <musikcore/audio/Buffer.h>
#include <musikcore/audio/Output.h>

#include <musikcore/audio/Dsp.h>
#include <musikcore/audio/PlaybackTypes.h>

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace musik { namespace core { namespace audio {

    class Stream {
    public:
        using Shared = std::shared_ptr<Stream>;

        static Shared Create(
            int samplesPerChannel = 2048, double bufferLengthSeconds = 5, StreamFlags options = StreamFlags::None);

        ~Stream();

        /* playback keeps the pool full. analyzers pull only what they need. */
        Buffer* GetNextPlaybackBuffer();
        Buffer* GetNextProcessedOutputBuffer();
        void RecycleBuffer(Buffer* buffer);

        void SetSeekPending(bool pending);
        void WaitForReadAhead();
        double SetPosition(double seconds);
        double GetDuration();
        bool OpenStream(std::string uri, musik::core::audio::Output* output);
        bool OpenDecoder(std::string uri, musik::core::audio::Output* output);
        bool Prebuffer();
        void Interrupt();
        int GetCapabilities();
        bool GetInitialFormat(mc_audio_format& format) const;

        /* the reader owns decoder state until the last queued slice is taken. */
        mc_result DecodeStatus() const { return this->reader.joinable() ? MC_OK : this->decodeStatus; }
        bool Eof() const { return !this->reader.joinable() && this->done; }

    private:
        using BufferList = std::deque<Buffer*>;

        Stream(int samplesPerChannel, double bufferLengthSeconds, StreamFlags options);

        bool GetNextBufferFromDecoder();
        Buffer* DecodeBuffer();
        void ReadAhead();
        Buffer* TakeBuffer();

        long decoderSampleRate;
        long decoderChannels;
        mc_stream dataStream = MC_STREAM_DEFAULT;
        mc_decoder decoder = MC_DECODER_DEFAULT;
        std::mutex sourceMutex;
        std::once_flag deliverInterrupt;
        bool interruptRequested {};
        bool seekPending {};

        std::thread reader;
        std::condition_variable changed;
        bool readerFinished {};

        BufferList recycledBuffers;
        BufferList filledBuffers;

        mc_audio_scratch_buffer* scratch = nullptr;
        mc_pcm_view decoded = MC_PCM_VIEW_DEFAULT;
        bool decoderEnded = false;
        mc_result decodeStatus = MC_OK;
        long decoderSampleOffset;
        long decoderSamplesRemain;
        uint64_t decoderPosition;

        musik::core::audio::StreamFlags options;
        int samplesPerChannel;
        long samplesPerBuffer;
        int bufferCount;
        bool done;
        double bufferLengthSeconds;
        int capabilities;

        float* rawBuffer;

        std::vector<std::shared_ptr<Dsp>> dsps;
    };

} } }
