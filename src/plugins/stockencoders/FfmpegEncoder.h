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

#include <musikcore/plugin/encoder.h>
#include <musikcore/plugin.h>
#include <string>
#include <vector>

extern "C" {
    #pragma warning(push, 0)
    #include <libavcodec/avcodec.h>
    #include <libavcodec/version.h>
    #include <libavformat/avio.h>
    #include <libavformat/avformat.h>
    #include <libavutil/audio_fifo.h>
    #include <libswresample/swresample.h>
    #pragma warning(pop)
}

#if LIBAVCODEC_VERSION_MAJOR >= 59
using AVCodecCompat = const AVCodec;
#else
using AVCodecCompat = AVCodec;
#endif

class FfmpegEncoder {
public:
    FfmpegEncoder(const std::string& format, const mc_plugin_host& host);

    void Release();
    bool Initialize(size_t rate, size_t channels, size_t bitrate);
    int Encode(const mc_pcm_view& pcm, char** data);
    int Flush(char** data);
    bool Finalize(const char* uri);

    bool Initialize(const mc_stream& out, size_t rate, size_t channels, size_t bitrate);
    bool Encode(const mc_pcm_view& pcm);
    bool Finalize();

private:
    void LogError(const std::string& message);
    void LogAvError(const std::string& method, int error);
    void Cleanup();
    bool OpenOutputCodec(size_t rate, size_t channels, size_t bitrate);
    bool OpenOutputContext();
    int ReturnBlock(char** data);
    bool WriteOutputHeader();
    bool WriteOutputTrailer();
    bool ConvertAndEncode(const uint8_t* input, int frames);
    bool PrepareFrame(AVFrame*& frame, int samples);
    bool SendReceiveAndWriteFrame(AVFrame* frame);

    mc_plugin_host logHost;
    bool isValid;
    mc_stream out = MC_STREAM_DEFAULT;
    std::vector<char> encodedBytes;
    int pendingBytes { 0 };
    AVAudioFifo* outputFifo;
    AVCodecCompat* outputCodec;
    AVCodecContext* outputContext;
    AVFormatContext* outputFormatContext;
    AVIOContext* ioContext;
    AVFrame* outputFrame;
    AVFrame* resampledFrame;
    SwrContext* resampler;
    int64_t globalTimestamp;
    std::string format;
    int inputChannelCount;
    int inputSampleRate;
};
