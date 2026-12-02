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

#include "WasapiRenderer.h"
#include "WasapiDevices.h"

#include <audioclient.h>
#include <ks.h>
#include <ksmedia.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

using Microsoft::WRL::ComPtr;

namespace {
    class SharedRenderer final : public wasapi::Renderer {
    public:
        ~SharedRenderer() override {
            if (this->client) {
                this->client->Stop();
                this->client->Reset();
            }
            this->streamVolume.Reset();
            this->render.Reset();
            this->client.Reset();
            if (this->audioEvent) {
                if (!CloseHandle(this->audioEvent)) {
                    std::fputs("WASAPI output: cannot close audio event\n", stderr);
                    std::abort();
                }
                this->audioEvent = nullptr;
            }
        }

        mc_result Open(mc_string_view device) override {
            return wasapi::OpenClient(device, this->client.GetAddressOf());
        }

        mc_result Prepare(const mc_output_options& options) override {
            if (!options.format.channels || options.format.channels > USHRT_MAX / sizeof(float) ||
                options.format.sample_rate > UINT_MAX / (options.format.channels * sizeof(float)))
            {
                return MC_ERROR_UNSUPPORTED;
            }
            WAVEFORMATEXTENSIBLE format {};
            format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
            format.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
            format.Format.nChannels = static_cast<WORD>(options.format.channels);
            format.Format.nSamplesPerSec = options.format.sample_rate;
            format.Format.wBitsPerSample = 32;
            format.Format.nBlockAlign = static_cast<WORD>(options.format.channels * sizeof(float));
            format.Format.nAvgBytesPerSec = format.Format.nSamplesPerSec * format.Format.nBlockAlign;
            format.Samples.wValidBitsPerSample = 32;
            format.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
            switch (options.format.channels) {
                case 1:
                    format.dwChannelMask = KSAUDIO_SPEAKER_MONO;
                    break;
                case 2:
                    format.dwChannelMask = KSAUDIO_SPEAKER_STEREO;
                    break;
                case 4:
                    format.dwChannelMask = KSAUDIO_SPEAKER_QUAD;
                    break;
                case 5:
                    format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT | SPEAKER_FRONT_CENTER |
                        SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT;
                    break;
                case 6:
                    format.dwChannelMask = KSAUDIO_SPEAKER_5POINT1;
                    break;
                default:
                    break;
            }
            WAVEFORMATEX* closest = nullptr;
            const HRESULT supported =
                this->client->IsFormatSupported(AUDCLNT_SHAREMODE_SHARED, &format.Format, &closest);
            CoTaskMemFree(closest);
            DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK;
            if (supported != S_OK) {
                flags |= AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
            }
            this->audioEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!this->audioEvent ||
                FAILED(this->client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, &format.Format, nullptr)) ||
                FAILED(this->client->SetEventHandle(this->audioEvent)) ||
                FAILED(this->client->GetBufferSize(&this->capacity)) ||
                FAILED(this->client->GetService(IID_PPV_ARGS(this->render.GetAddressOf()))) ||
                FAILED(this->client->GetService(IID_PPV_ARGS(this->streamVolume.GetAddressOf()))))
            {
                return MC_ERROR_IO;
            }
            this->format = options.format;
            this->queueLimit = options.queue_capacity_frames
                ? static_cast<UINT32>(std::min<size_t>(this->capacity, options.queue_capacity_frames))
                : this->capacity;
            if (this->SetVolume(options.initial_volume) != MC_OK || !this->FillStartupSilence() ||
                FAILED(this->client->Start()))
            {
                return MC_ERROR_IO;
            }
            this->waitingForPcm = true;
            return MC_OK;
        }

        HANDLE AudioEvent() const override { return this->audioEvent; }
        bool NeedsAudioEvent() const override { return this->waitingForPcm || this->timingPending; }
        UINT32 QueueLimit() const override { return this->queueLimit; }

        void OnAudioEvent(bool idle) override {
            if (idle && this->waitingForPcm && !this->FillStartupSilence()) {
                /* Queue() handles endpoint invalidation and rerouting. */
                this->waitingForPcm = false;
            }
        }

        HRESULT Available(UINT32& frames) override {
            UINT32 padding = 0;
            const HRESULT result = this->client->GetCurrentPadding(&padding);
            if (FAILED(result)) {
                return result;
            }
            if (padding > this->capacity) {
                return E_FAIL;
            }
            const auto musicPadding = static_cast<UINT32>(std::min<uint64_t>(padding, this->submittedFrames));
            frames = std::min<UINT32>(this->capacity - padding, this->queueLimit - musicPadding);
            return S_OK;
        }

        mc_result Write(const float* pcm, UINT32 frames) override {
            BYTE* destination = nullptr;
            if (FAILED(this->render->GetBuffer(frames, &destination))) {
                return MC_ERROR_IO;
            }

            std::memcpy(destination, pcm, static_cast<size_t>(frames) * this->format.channels * sizeof(float));

            if (FAILED(this->render->ReleaseBuffer(frames, 0))) {
                return MC_ERROR_IO;
            }

            this->waitingForPcm = false;
            this->submittedFrames += frames;
            return MC_OK;
        }

        mc_result DrainStatus(bool, bool& done) override {
            UINT32 padding = 0;
            if (FAILED(this->client->GetCurrentPadding(&padding))) {
                return MC_ERROR_IO;
            }
            done = !padding || !this->submittedFrames;
            return MC_OK;
        }

        mc_result Pause() override { return SUCCEEDED(this->client->Stop()) ? MC_OK : MC_ERROR_IO; }

        mc_result Resume() override { return SUCCEEDED(this->client->Start()) ? MC_OK : MC_ERROR_IO; }

        mc_result Flush() override {
            if (FAILED(this->client->Stop()) || FAILED(this->client->Reset()) || !this->FillStartupSilence() ||
                FAILED(this->client->Start()))
            {
                return MC_ERROR_IO;
            }
            this->waitingForPcm = true;
            this->submittedFrames = 0;
            this->timingPending = false;
            return MC_OK;
        }

        mc_result SetVolume(double value) override {
            if (!this->streamVolume) {
                return MC_OK;
            }
            UINT32 channels = 0;
            if (FAILED(this->streamVolume->GetChannelCount(&channels))) {
                return MC_ERROR_IO;
            }
            for (UINT32 i = 0; i < channels; ++i) {
                if (FAILED(this->streamVolume->SetChannelVolume(i, static_cast<float>(value)))) {
                    return MC_ERROR_IO;
                }
            }
            return MC_OK;
        }

        bool ReadTiming(mc_output_timing& snapshot, uint64_t generation) noexcept override {
            UINT32 padding = 0;
            if (!this->client || FAILED(this->client->GetCurrentPadding(&padding)) || padding > this->capacity) {
                return false;
            }
            const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
            if (now <= 0) {
                return false;
            }
            this->timingPending = padding != 0 && this->submittedFrames != 0;
            /* Padding counts frames not yet consumed by the audio engine. Some
            consumed frames may still be in the device pipeline, so this is an estimate. */
            snapshot.valid_flags = MC_OUTPUT_TIMING_PLAYED | MC_OUTPUT_TIMING_ESTIMATED;
            snapshot.generation = generation;
            snapshot.frames_played_by_driver =
                this->submittedFrames - std::min<uint64_t>(padding, this->submittedFrames);
            snapshot.frames_played_timestamp_ns = static_cast<uint64_t>(now);
            return true;
        }

    private:
        // Keep the endpoint clock running while the decoder waits for its first
        // network read. Silence precedes all submitted music within this generation.
        bool FillStartupSilence() {
            UINT32 padding = 0;
            if (FAILED(this->client->GetCurrentPadding(&padding)) || padding > this->capacity) {
                return false;
            }
            UINT32 available = this->capacity - padding;
            if (!available) {
                return true;
            }
            BYTE* destination = nullptr;
            return SUCCEEDED(this->render->GetBuffer(available, &destination)) &&
                SUCCEEDED(this->render->ReleaseBuffer(available, AUDCLNT_BUFFERFLAGS_SILENT));
        }

        ComPtr<IAudioClient> client;
        ComPtr<IAudioRenderClient> render;
        ComPtr<IAudioStreamVolume> streamVolume;
        mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
        HANDLE audioEvent = nullptr;
        UINT32 capacity = 0;
        UINT32 queueLimit = 0;
        uint64_t submittedFrames = 0;
        bool waitingForPcm = false;
        bool timingPending = false;
    };
}

std::unique_ptr<wasapi::Renderer> wasapi::MakeSharedRenderer() noexcept {
    return std::unique_ptr<Renderer>(new (std::nothrow) SharedRenderer());
}
