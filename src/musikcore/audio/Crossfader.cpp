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
#include <musikcore/audio/Crossfader.h>
#include <musikcore/support/SettingKeys.h>
#include <musikcore/support/Settings.h>
#include <cmath>
#include <numbers>

#include <musikcore/common/Contract.h>
#include <cstring>

namespace musik { namespace core { namespace audio {

    /* one copied block of lookahead per decoder. the decoder immediately
    recycles its original buffer on its own worker. */
    class Crossfader::Input final : public Writer {
    public:
        Input(std::shared_ptr<Crossfader> mixer, Player& player)
        : mixer(std::move(mixer)), player(player) {}

        ~Input() override { this->Revoke(); }

        mc_result TryQueueAudioBuffer(Buffer& source) override {
            if (source.Channels() <= 0 || source.SampleRate() <= 0 || !source.BufferPointer() ||
                source.Samples() <= 0 || source.Samples() > source.Capacity() ||
                source.Samples() % source.Channels())
            {
                return MC_ERROR_INVALID_ARGUMENT;
            }
            {
                std::lock_guard lock(this->mixer->mutex);
                if (this->status != MC_OK) {
                    return this->status;
                }
                if (this->next->Samples()) {
                    return MC_ERROR_QUEUE_FULL;
                }
                this->next->SetSamples(source.Samples());
                this->next->CopyFormat(&source);
                this->next->SetPosition(source.Position());
                std::copy_n(source.BufferPointer(), source.Samples(), this->next->BufferPointer());
                if (!this->mixer->current) {
                    this->mixer->current = this;
                    this->mixer->fade = Fade::None;
                }
                this->mixer->Wake();
            }
            this->player.ReturnUnusedBuffer(&source);
            return MC_OK;
        }

        void ProcessCompletions() override {
            /* copying more PCM says nothing about what the listener can hear. */
            if (const auto audible = this->GetPosition(); audible && *audible > this->player.currentPosition.load()) {
                this->player.OnOutputProgress();
            }
        }

        void WaitForQueueSpace() noexcept override {
            std::unique_lock lock(this->mixer->mutex);
            this->mixer->changed.wait(lock, [&] {
                return this->status != MC_OK || this->player.Exited() || this->player.HasPendingSeek() ||
                    !this->next->Samples() || this->PlaybackStarted();
            });
        }

        bool HasPending() const noexcept override {
            std::lock_guard lock(this->mixer->mutex);
            return this->Pending();
        }

        void WaitForReturnedBuffer() noexcept override {
            std::unique_lock lock(this->mixer->mutex);
            this->mixer->changed.wait(lock, [&] {
                return !this->Pending() || this->player.HasPendingSeek() ||
                    this->PlaybackStarted();
            });
        }

        void Wake() noexcept override {
            std::lock_guard lock(this->mixer->mutex);
            this->mixer->Wake();
        }

        void Revoke() noexcept override {
            std::lock_guard lock(this->mixer->mutex);
            this->Finish(MC_ERROR_CANCELLED);
        }

        /* called under the mixer lock. retiring an input releases its
        unconsumed copy; the device owns any blocks already submitted. */
        void Finish(mc_result result) {
            this->status = result;
            this->next->SetSamples(0);
            if (this->mixer->current == this) {
                this->mixer->current = nullptr;
            }
            if (this->mixer->outgoing == this) {
                this->mixer->outgoing = nullptr;
            }
            if (this->mixer->deviceInput == this) {
                this->mixer->deviceInput = nullptr;
            }
            this->mixer->Wake();
        }

        mc_result ResetForSeek() override {
            std::lock_guard submit(this->mixer->submission);
            {
                std::lock_guard lock(this->mixer->mutex);
                if (this->status != MC_OK) {
                    return this->status;
                }
                if (this->mixer->outgoing == this) {
                    return MC_ERROR_CANCELLED;
                }
                this->next->SetSamples(0);
                /* a prepared track can seek its decoder before its first
                write. only the selected input has device audio to flush. */
                if (this->mixer->current != this) {
                    this->mixer->Wake();
                    return MC_OK;
                }
                this->mixer->deviceInput = nullptr;
                this->mixer->Wake();
            }
            return this->mixer->writer.ResetForSeek();
        }

        std::optional<double> GetPosition() const override {
            std::unique_lock lock(this->mixer->mutex, std::try_to_lock);
            if (!lock || this->mixer->deviceInput != this) {
                return {};
            }
            return this->mixer->writer.GetPosition();
        }
        mc_result PrewarmOutput(const mc_audio_format& format, size_t frames) override {
            return this->mixer->writer.PrewarmOutput(format, frames);
        }
        mc_result Drain() override {
            {
                std::lock_guard lock(this->mixer->mutex);
                if (this->status != MC_OK || this->mixer->current != this) {
                    return this->status;
                }
            }
            return this->mixer->writer.Drain();
        }
        mc_result StopAfterFailure() override {
            std::lock_guard lock(this->mixer->mutex);
            if (this->status == MC_ERROR_CANCELLED) {
                return MC_ERROR_CANCELLED;
            }
            /* the transport stops the device if its selected player failed.
            a failing outgoing player only releases its own input. */
            this->Finish(MC_ERROR_IO);
            return MC_OK;
        }

        std::shared_ptr<Crossfader> mixer;
        Player& player;
        std::unique_ptr<Buffer> next = std::make_unique<Buffer>();
        mc_result status = MC_OK;

    private:
        /* The first block can play while the device is still refusing the next
           write. Wake the decoder to report playing even if it cannot queue more PCM. */
        bool PlaybackStarted() const {
            return !this->player.notifiedStarted && this->mixer->deviceInput == this &&
                this->mixer->writer.GetPosition().value_or(0) > this->player.currentPosition.load();
        }

        bool Pending() const {
            return this->status == MC_OK && (this->next->Samples() || (this->mixer->current == this &&
                std::ranges::any_of(this->mixer->buffers, [](const auto& b) { return b->Samples() > 0; })));
        }
    };

    Crossfader::Input& Crossfader::Port(Player& player) {
        /* the transport selects players created with this mixer as their destination. */
        auto* input = dynamic_cast<Input*>(player.writer.get());
        musik::contract::Assert(input && input->mixer.get() == this, "crossfade player belongs to another destination");
        return *input;
    }

    std::unique_ptr<Buffer>* Crossfader::FreeBuffer() {
        for (auto& block : this->buffers) {
            if (!block->Samples()) {
                return &block;
            }
        }
        return nullptr;
    }

    void Crossfader::CompleteBuffer(Buffer* block, mc_result status) {
        Stream::Shared failedSource;
        {
            std::lock_guard lock(this->mutex);
            block->SetSamples(0);
            if (status != MC_OK && status != MC_ERROR_CANCELLED && this->current) {
                failedSource = this->current->player.stream;
                this->current->Finish(status);
            }
            this->Wake();
        }
        /* the selected decoder may be waiting on a network read. interrupt
        that source so its worker handles the device error and stops playback. */
        if (failedSource) {
            failedSource->Interrupt();
        }
    }

    void Crossfader::Run(std::stop_token stop) {
        for (;;) {
            this->writer.ProcessCompletions();
            std::unique_lock lock(this->mutex);
            if (stop.stop_requested() && !this->writer.HasPending()) {
                return;
            }
            auto* slot = this->FreeBuffer();
            if (!slot || !this->current || !this->current->next->Samples()) {
                lock.unlock();
                this->writer.WaitForReturnedBuffer();
                continue;
            }
            if (this->deviceInput != this->current) {
                this->writer.BeginTrack();
                this->deviceInput = this->current;
            }
            /* exchange storage so the decoder gets an empty block immediately.
            the rendered block stays in the pool until the device returns it. */
            slot->swap(this->current->next);
            Buffer* block = slot->get();
            this->Wake();
            this->Mix(*block, lock);
            lock.unlock();
            const auto status = this->Submit(*block);
            if (status != MC_OK) {
                this->CompleteBuffer(block, status);
            }

        }
    }

    void Crossfader::Mix(Buffer& block, std::unique_lock<std::mutex>& lock) {
        const auto channels = block.Channels();
        const size_t frames = block.Samples() / channels;
        const double frameSeconds = 1.0 / block.SampleRate();
        size_t pos = 0;
        std::optional<std::chrono::steady_clock::time_point> deadline;
        while (this->fade != Fade::None && pos < frames && this->deviceInput == this->current && this->current) {
            if (this->outgoing && !this->outgoing->next->Samples()) {
                /* leave one block of headroom for the write. a late tail
                can rejoin on the next block while the fade is still running. */
                if (!deadline) {
                    const auto blockSeconds = frames * frameSeconds;
                    const auto spare = std::clamp(this->writer.QueuedSeconds() - blockSeconds, 0.0, blockSeconds);
                    deadline = std::chrono::steady_clock::now() +
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(spare));
                }
                if (std::chrono::steady_clock::now() < *deadline &&
                    this->changed.wait_until(lock, *deadline, [&] {
                        return !this->outgoing || this->outgoing->next->Samples() || this->deviceInput != this->current;
                    }))
                {
                    continue;
                }
            }
            Buffer* tail = this->outgoing && this->outgoing->next->Samples() ? this->outgoing->next.get() : nullptr;
            const size_t count = tail ? std::min(frames - pos, size_t(tail->Samples() / tail->Channels())) : frames - pos;
            const bool fadingIn = this->fade == Fade::In;
            for (size_t i = 0; i < count; ++i, ++pos) {
                const double angle = std::min(1.0, this->fadeElapsed / this->durationSeconds) * std::numbers::pi / 2;
                this->fadeElapsed += frameSeconds;
                const float out = this->initialGain * std::cos(angle);
                const float gain = fadingIn ? std::sin(angle) : out;
                for (int ch = 0; ch < channels; ++ch) {
                    auto& sample = block.BufferPointer()[pos * channels + ch];
                    sample *= gain;
                    if (tail && tail->Channels() == channels && tail->SampleRate() == block.SampleRate()) {
                        sample += tail->BufferPointer()[i * channels + ch] * out;
                    }
                }
            }
            if (tail) {
                const long used = count * tail->Channels();
                const long left = tail->Samples() - used;
                if (left) {
                    std::memmove(tail->BufferPointer(), tail->BufferPointer() + used, left * sizeof(float));
                }
                tail->SetSamples(left);
                if (!left) {
                    this->Wake();
                }
            }
            if (this->fadeElapsed >= this->durationSeconds) {
                if (this->outgoing) {
                    this->outgoing->Finish(MC_ERROR_CANCELLED);
                }
                if (fadingIn) {
                    this->fade = Fade::None;
                }
            }
        }
    }

    mc_result Crossfader::Submit(Buffer& block) {
        for (;;) {
            this->writer.ProcessCompletions();
            {
                std::lock_guard submit(this->submission);
                const auto status = this->writer.TryQueueAudioBuffer(block, [this] {
                    std::lock_guard lock(this->mutex);
                    /* a fade can start while the device is full. the pending
                    block still precedes the first mixed block unless its
                    input was revoked or the new track sought past it. */
                    return this->current && this->deviceInput &&
                        (this->deviceInput == this->current || this->deviceInput == this->outgoing);
                });
                if (status != MC_ERROR_QUEUE_FULL) {
                    return status;
                }
            }
            this->writer.WaitForQueueSpace();
        }
    }

    Crossfader::Crossfader(std::shared_ptr<Output> output)
    : output(std::move(output)), writer(*this->output, *this) {
        for (auto& buffer : this->buffers) {
            buffer = std::make_unique<Buffer>();
        }
        this->worker = std::jthread([this](std::stop_token stop) { this->Run(stop); });
    }

    Crossfader::~Crossfader() {
        this->worker.request_stop();
        this->Wake();
        this->worker.join();
    }

    void Crossfader::Wake() {
        this->writer.Wake();
        this->changed.notify_all();
    }

    std::unique_ptr<Writer> Crossfader::CreateInput(Player& player) {
        return std::make_unique<Input>(this->shared_from_this(), player);
    }

    void Crossfader::LoadDuration() {
        const int ms = Settings::ForComponent(prefs::components::Settings)->GetInt(
            MC_SETTING_KEY_CROSSFADE_DURATION_MS, prefs::DefaultCrossfadeDurationMs);
        std::lock_guard lock(this->mutex);
        this->durationSeconds = prefs::CrossfadeDurationMs(ms) / 1000.0;
    }

    double Crossfader::DurationSeconds() const noexcept {
        return this->durationSeconds;
    }

    void Crossfader::StartTransition(Player& outgoing, Player& incoming) {
        std::lock_guard lock(this->mutex);
        auto& tail = this->Port(outgoing);
        this->outgoing = tail.status == MC_OK ? &tail : nullptr;
        this->current = &this->Port(incoming);
        this->initialGain = this->CurrentGain();
        this->fade = Fade::In;
        this->fadeElapsed = 0;
        this->Wake();
    }

    void Crossfader::FadeIn(Player* player) {
        std::lock_guard lock(this->mutex);
        this->current = &this->Port(*player);
        this->fade = Fade::In;
        this->fadeElapsed = 0;
        this->Wake();
    }

    void Crossfader::FadeOut(Player& player) {
        std::lock_guard lock(this->mutex);
        this->current = &this->Port(player);
        this->initialGain = this->CurrentGain();
        this->fade = Fade::Out;
        this->fadeElapsed = 0;
        this->Wake();
    }

    float Crossfader::CurrentGain() const {
        const auto angle = std::min(1.0, this->fadeElapsed / this->durationSeconds) * std::numbers::pi / 2;
        switch (this->fade) {
            case Fade::None: return 1;
            case Fade::In: return std::sin(angle);
            default: return this->initialGain * std::cos(angle);
        }
    }

    void Crossfader::Clear() {
        std::lock_guard lock(this->mutex);
        this->outgoing = nullptr;
        this->fade = Fade::None;
        this->Wake();
    }

} } }
