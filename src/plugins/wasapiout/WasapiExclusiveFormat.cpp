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

#include "WasapiExclusiveFormat.h"

#include <ks.h>
#include <ksmedia.h>

#include <algorithm>
#include <bit>
#include <climits>
#include <cmath>
#include <cstring>

namespace {
    DWORD speakerMask(uint32_t channels) {
        switch (channels) {
            case 1:
                return KSAUDIO_SPEAKER_MONO;
            case 2:
                return KSAUDIO_SPEAKER_STEREO;
            case 3:
                return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER;
            case 4:
                return SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER | SPEAKER_BACK_CENTER;
            case 5:
                return KSAUDIO_SPEAKER_5POINT1_SURROUND & ~SPEAKER_LOW_FREQUENCY;
            case 6:
                return KSAUDIO_SPEAKER_5POINT1_SURROUND;
            case 7:
                return KSAUDIO_SPEAKER_5POINT1_SURROUND | SPEAKER_BACK_CENTER;
            case 8:
                return KSAUDIO_SPEAKER_7POINT1_SURROUND;
            default:
                return 0;
        }
    }

    struct Encoding {
        WORD bits;
        WORD validBits;
        bool floating;
    };

    constexpr Encoding encodings[] {
        { 32, 32, true },
        { 32, 24, false },
        { 24, 24, false },
        { 32, 32, false },
        { 16, 16, false },
        { 32, 20, false },
        { 24, 20, false },
    };
}

HRESULT wasapi::FindExclusiveFormat(IAudioClient& client, const mc_audio_format& pcm, WAVEFORMATEXTENSIBLE& format) {
    if (!pcm.sample_rate || !pcm.channels || pcm.channels > USHRT_MAX / sizeof(float) ||
        pcm.sample_rate > UINT_MAX / (pcm.channels * sizeof(float)) ||
        (pcm.channel_layout && static_cast<uint32_t>(std::popcount(pcm.channel_layout)) != pcm.channels))
    {
        return AUDCLNT_E_UNSUPPORTED_FORMAT;
    }

    for (const auto encoding : encodings) {
        const WORD alignment = static_cast<WORD>(pcm.channels * (encoding.bits / CHAR_BIT));
        format = {
            .Format = {
                .wFormatTag = WAVE_FORMAT_EXTENSIBLE,
                .nChannels = static_cast<WORD>(pcm.channels),
                .nSamplesPerSec = pcm.sample_rate,
                .nAvgBytesPerSec = pcm.sample_rate * alignment,
                .nBlockAlign = alignment,
                .wBitsPerSample = encoding.bits,
                .cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX),
            },
            .Samples = { .wValidBitsPerSample = encoding.validBits },
            .dwChannelMask = pcm.channel_layout ? pcm.channel_layout : speakerMask(pcm.channels),
            .SubFormat = encoding.floating ? KSDATAFORMAT_SUBTYPE_IEEE_FLOAT : KSDATAFORMAT_SUBTYPE_PCM,
        };

        HRESULT result = client.IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &format.Format, nullptr);
        if (result != AUDCLNT_E_UNSUPPORTED_FORMAT && result != S_FALSE) {
            return result;
        }
        /* some drivers accept conventional mono or stereo only as WAVEFORMATEX. */
        if (pcm.channels <= 2 && format.dwChannelMask == speakerMask(pcm.channels) &&
            encoding.bits == encoding.validBits)
        {
            const auto extensible = format.Format;
            format.Format.wFormatTag = encoding.floating ? WAVE_FORMAT_IEEE_FLOAT : WAVE_FORMAT_PCM;
            format.Format.cbSize = 0;
            result = client.IsFormatSupported(AUDCLNT_SHAREMODE_EXCLUSIVE, &format.Format, nullptr);
            if (result != AUDCLNT_E_UNSUPPORTED_FORMAT && result != S_FALSE) {
                return result;
            }
            format.Format = extensible;
        }
    }
    return AUDCLNT_E_UNSUPPORTED_FORMAT;
}

mc_result wasapi::GetExclusiveDefaultFormat(IAudioClient& client, const WAVEFORMATEX& mix, mc_audio_format& format) {
    /* prefer the endpoint's configured rate, then probe common decoder rates
    for the same channel count. only return a format the endpoint accepted. */
    const uint32_t rates[] { mix.nSamplesPerSec, 48000, 44100, 96000, 88200, 192000, 176400, 32000, 22050, 16000 };
    mc_audio_format candidate = MC_AUDIO_FORMAT_DEFAULT;
    candidate.channels = mix.nChannels;
    for (const auto rate : rates) {
        candidate.sample_rate = rate;
        WAVEFORMATEXTENSIBLE deviceFormat {};
        const auto result = FindExclusiveFormat(client, candidate, deviceFormat);
        if (result == S_OK) {
            format = candidate;
            return MC_OK;
        }
        if (result != AUDCLNT_E_UNSUPPORTED_FORMAT) {
            return ExclusiveResult(result);
        }
    }
    return MC_ERROR_UNSUPPORTED;
}

void wasapi::WriteExclusivePcm(
    const WAVEFORMATEXTENSIBLE& format, const float* pcm, size_t samples, float volume, BYTE* destination) {
    const auto& wave = format.Format;
    if (wave.wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
        (wave.wFormatTag == WAVE_FORMAT_EXTENSIBLE && format.SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT))
    {
        if (volume == 1.0f) {
            std::memcpy(destination, pcm, samples * sizeof(float));
        }
        else {
            auto* output = reinterpret_cast<float*>(destination);
            for (size_t i = 0; i < samples; ++i) {
                output[i] = pcm[i] * volume;
            }
        }
        return;
    }

    const auto bits = wave.wBitsPerSample;
    const auto validBits = format.Samples.wValidBitsPerSample;
    const auto scale = int64_t { 1 } << (validBits - 1);
    const auto bytes = bits / CHAR_BIT;
    for (size_t i = 0; i < samples; ++i) {
        const double value = static_cast<double>(pcm[i]) * volume;
        const auto rounded = std::isnan(value)
            ? int64_t { 0 }
            : static_cast<int64_t>(std::llround(std::clamp(value, -1.0, 1.0) * scale));
        const auto clipped = std::clamp(rounded, -scale, scale - 1);
        /* WAVEFORMATEXTENSIBLE left-aligns valid PCM bits in the sample container. */
        const auto packed = static_cast<uint32_t>(clipped) << (bits - validBits);
        for (int byte = 0; byte < bytes; ++byte) {
            *destination++ = static_cast<BYTE>(packed >> (CHAR_BIT * byte));
        }
    }
}

mc_result wasapi::ExclusiveResult(HRESULT result) {
    if (SUCCEEDED(result)) {
        return MC_OK;
    }
    switch (result) {
        case AUDCLNT_E_DEVICE_IN_USE:
            return MC_ERROR_BUSY;
        case AUDCLNT_E_EXCLUSIVE_MODE_NOT_ALLOWED:
            return MC_ERROR_PLUGIN;
        case AUDCLNT_E_UNSUPPORTED_FORMAT:
            return MC_ERROR_UNSUPPORTED;
        default:
            return MC_ERROR_IO;
    }
}
