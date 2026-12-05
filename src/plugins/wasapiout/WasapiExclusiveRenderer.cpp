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
#include "WasapiExclusiveFormat.h"

#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {
    class ExclusiveRenderer final : public wasapi::Renderer {
    public:
        explicit ExclusiveRenderer(const mc_plugin_host* host) : host(host) {}

        ~ExclusiveRenderer() override {
            if (this->client) {
                this->client->Stop();
            }
            this->clock.Reset();
            this->render.Reset();
            this->client.Reset();
            if (this->event && !CloseHandle(this->event)) {
                std::fputs("WASAPI output: cannot close audio event\n", stderr);
                std::abort();
            }
        }

        mc_result Open(mc_string_view device) override {
            return wasapi::OpenClient(device, this->client.GetAddressOf(), this->endpoint.GetAddressOf());
        }

        mc_result Prepare(const mc_output_options& options) override {
            const auto gain = this->SetVolume(options.initial_volume);
            if (gain != MC_OK) {
                return gain;
            }
            this->duplicateMono = false;
            auto result = wasapi::FindExclusiveFormat(*this->client.Get(), options.format, this->format);
            if (result == AUDCLNT_E_UNSUPPORTED_FORMAT && options.format.channels == 1 &&
                (!options.format.channel_layout || options.format.channel_layout == SPEAKER_FRONT_CENTER))
            {
                auto stereo = options.format;
                stereo.channels = 2;
                stereo.channel_layout = 0;
                result = wasapi::FindExclusiveFormat(*this->client.Get(), stereo, this->format);
                this->duplicateMono = result == S_OK;
            }
            if (result != S_OK) {
                return wasapi::ExclusiveResult(result);
            }
            REFERENCE_TIME period = 0;
            result = this->client->GetDevicePeriod(nullptr, &period);
            if (FAILED(result)) {
                return wasapi::ExclusiveResult(result);
            }

            this->event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!this->event) {
                return MC_ERROR_IO;
            }
            result = this->Initialize(period);
            if (result == AUDCLNT_E_BUFFER_SIZE_NOT_ALIGNED) {
                UINT32 alignedFrames = 0;
                result = this->client->GetBufferSize(&alignedFrames);
                if (FAILED(result)) {
                    return wasapi::ExclusiveResult(result);
                }
                constexpr uint64_t ticksPerSecond = 10000000;
                const auto rate = this->format.Format.nSamplesPerSec;
                period = static_cast<REFERENCE_TIME>((ticksPerSecond * alignedFrames + rate / 2) / rate);
                this->client.Reset();
                result = this->endpoint->Activate(
                    __uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(this->client.GetAddressOf()));
                if (FAILED(result)) {
                    return wasapi::ExclusiveResult(result);
                }
                result = this->Initialize(period);
            }
            if (FAILED(result)) {
                return wasapi::ExclusiveResult(result);
            }
            this->endpoint.Reset();

            result = this->client->SetEventHandle(this->event);
            if (SUCCEEDED(result)) {
                result = this->client->GetBufferSize(&this->capacity);
            }
            if (FAILED(result) || !this->capacity) {
                return FAILED(result) ? wasapi::ExclusiveResult(result) : MC_ERROR_IO;
            }
            result = this->client->GetService(IID_PPV_ARGS(this->render.GetAddressOf()));
            if (SUCCEEDED(result)) {
                result = this->client->GetService(IID_PPV_ARGS(this->clock.GetAddressOf()));
            }
            if (FAILED(result)) {
                return wasapi::ExclusiveResult(result);
            }

            this->queueLimit = options.queue_capacity_frames ? options.queue_capacity_frames
                                                             : static_cast<uint64_t>(this->capacity) * 3;
            this->stagingLimit = static_cast<UINT32>(std::min<uint64_t>(this->capacity, this->queueLimit));
            const auto channels = this->format.Format.nChannels;
            if (this->stagingLimit > this->staging.max_size() / channels) {
                return MC_ERROR_INTERNAL;
            }
            try {
                this->staging.resize(static_cast<size_t>(this->stagingLimit) * channels);
            }
            catch (const std::bad_alloc&) {
                return MC_ERROR_INTERNAL;
            }
            return wasapi::ExclusiveResult(this->PrimeAndStart());
        }

        HANDLE AudioEvent() const override { return this->event; }
        bool NeedsAudioEvent() const override { return SUCCEEDED(this->eventError); }
        UINT32 QueueLimit() const override { return this->stagingLimit; }

        void OnAudioEvent(bool) override {
            if (FAILED(this->eventError)) {
                return;
            }

            /* WASAPI alternates two buffers. When a slot becomes writable again,
            its previous packet has finished. The first event opens the second slot. */
            this->played += this->packets[this->nextPacket];
            this->packets[this->nextPacket] = 0;
            const UINT32 frames = this->staged == this->stagingLimit || this->draining ? this->staged : 0;
            const auto result = this->SubmitPacket(frames);
            if (SUCCEEDED(result)) {
                this->staged -= frames;
                this->packets[this->nextPacket] = frames;
            }
            else if (result != AUDCLNT_E_BUFFER_ERROR) {
                this->eventError = result;
            }
            this->nextPacket ^= 1;
        }

        HRESULT Available(UINT32& frames) override {
            const auto result = this->StreamStatus();
            if (SUCCEEDED(result)) {
                const auto queued = static_cast<uint64_t>(this->packets[0]) + this->packets[1] + this->staged;
                frames = static_cast<UINT32>(
                    std::min<uint64_t>(this->stagingLimit - this->staged, this->queueLimit - queued));
            }
            return result;
        }

        mc_result Write(const float* pcm, UINT32 frames) override {
            const auto channels = this->format.Format.nChannels;
            auto* destination = this->staging.data() + static_cast<size_t>(this->staged) * channels;
            if (this->duplicateMono) {
                for (UINT32 frame = 0; frame < frames; ++frame) {
                    *destination++ = pcm[frame];
                    *destination++ = pcm[frame];
                }
            }
            else {
                std::memcpy(destination, pcm, static_cast<size_t>(frames) * channels * sizeof(float));
            }
            this->staged += frames;
            this->draining = false;
            return MC_OK;
        }

        mc_result DrainStatus(bool paused, bool& done) override {
            const auto result = this->StreamStatus();
            if (FAILED(result)) {
                return wasapi::ExclusiveResult(result);
            }
            done = !this->staged && !this->packets[0] && !this->packets[1];
            if (!paused) {
                this->draining = !done;
            }
            return MC_OK;
        }

        bool ReadTiming(mc_output_timing& snapshot, uint64_t generation) noexcept override {
            const auto now = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch())
                                 .count();
            if (now <= 0) {
                return false;
            }
            snapshot.valid_flags = MC_OUTPUT_TIMING_PLAYED | MC_OUTPUT_TIMING_ESTIMATED;
            snapshot.generation = generation;
            snapshot.frames_played_by_driver = this->played;
            snapshot.frames_played_timestamp_ns = static_cast<uint64_t>(now);
            return true;
        }

        mc_result Pause() override { return wasapi::ExclusiveResult(this->client->Stop()); }
        mc_result Resume() override { return wasapi::ExclusiveResult(this->client->Start()); }

        mc_result Flush() override {
            auto result = this->client->Stop();
            if (SUCCEEDED(result)) {
                result = this->client->Reset();
            }
            if (FAILED(result)) {
                return wasapi::ExclusiveResult(result);
            }
            if (!ResetEvent(this->event)) {
                return MC_ERROR_IO;
            }
            this->eventError = S_OK;
            this->staged = 0;
            this->packets[0] = this->packets[1] = 0;
            this->played = 0;
            this->draining = false;
            return wasapi::ExclusiveResult(this->PrimeAndStart());
        }

        mc_result SetVolume(double value) override {
            if (!(value >= 0.0 && value <= 1.0)) {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            this->volume = static_cast<float>(value);
            return MC_OK;
        }

    private:
        HRESULT Initialize(REFERENCE_TIME period) {
            return this->client->Initialize(AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, period,
                period, &this->format.Format, nullptr);
        }

        HRESULT PrimeAndStart() {
            const auto result = this->SubmitPacket(0);
            this->nextPacket = 1;
            return SUCCEEDED(result) ? this->client->Start() : result;
        }

        HRESULT StreamStatus() {
            if (FAILED(this->eventError)) {
                return this->eventError;
            }
            /* endpoint notifications can wake a waiter before a failed render
            event. Query the clock so removal can enter the worker's reroute path. */
            UINT64 position = 0;
            return this->ReportFailure("IAudioClock::GetPosition", this->clock->GetPosition(&position, nullptr));
        }

        HRESULT SubmitPacket(UINT32 frames) {
            BYTE* destination = nullptr;
            const auto result = this->render->GetBuffer(this->capacity, &destination);
            if (FAILED(result)) {
                return result == AUDCLNT_E_BUFFER_ERROR ? result : this->ReportFailure("GetBuffer", result);
            }
            if (!frames || this->volume == 0.0f) {
                return this->ReportFailure("ReleaseBuffer",
                    this->render->ReleaseBuffer(this->capacity, AUDCLNT_BUFFERFLAGS_SILENT));
            }

            const auto& wave = this->format.Format;
            const auto samples = static_cast<size_t>(frames) * wave.nChannels;
            wasapi::WriteExclusivePcm(this->format, this->staging.data(), samples, this->volume, destination);
            const auto used = static_cast<size_t>(frames) * wave.nBlockAlign;
            std::memset(destination + used, 0, static_cast<size_t>(this->capacity - frames) * wave.nBlockAlign);
            return this->ReportFailure("ReleaseBuffer", this->render->ReleaseBuffer(this->capacity, 0));
        }

        HRESULT ReportFailure(const char* operation, HRESULT result) const {
            if (FAILED(result) && this->host && this->host->log) {
                char message[128];
                const auto length = std::snprintf(message, sizeof(message), "%s failed (0x%08lX)",
                    operation, static_cast<unsigned long>(result));
                if (length > 0 && static_cast<size_t>(length) < sizeof(message)) {
                    this->host->log(this->host->host_context, MC_LOG_ERROR, { "WASAPI exclusive", 16 },
                        { message, static_cast<size_t>(length) });
                }
            }
            return result;
        }

        const mc_plugin_host* host;
        ComPtr<IMMDevice> endpoint;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioRenderClient> render;
        ComPtr<IAudioClock> clock;
        WAVEFORMATEXTENSIBLE format {};
        HANDLE event = nullptr;
        UINT32 capacity = 0;
        UINT32 stagingLimit = 0;
        uint64_t queueLimit = 0;
        std::vector<float> staging;
        UINT32 staged = 0;
        UINT32 packets[2] {};
        unsigned nextPacket = 0;
        uint64_t played = 0;
        bool draining = false;
        bool duplicateMono = false;
        HRESULT eventError = S_OK;
        float volume = 1.0f;
    };
}

std::unique_ptr<wasapi::Renderer> wasapi::MakeExclusiveRenderer(const mc_plugin_host* host) noexcept {
    return std::unique_ptr<Renderer>(new (std::nothrow) ExclusiveRenderer(host));
}
