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

#include <musikcore/debug.h>
#include <musikcore/audio/Stream.h>
#include <musikcore/audio/Player.h>
#include <musikcore/audio/PlaybackMath.h>
#include <musikcore/audio/Visualizer.h>
#include <musikcore/audio/PlaybackTypes.h>

#include <algorithm>
#include <array>
#include <math.h>

#include <musikcore/visualizer.h>


using namespace musik::core::audio;
using namespace musik::core::sdk;

using std::min;
using std::max;

static std::string TAG = "Player";
Player::Player(const std::string& url, std::shared_ptr<Output> output, Drain drain, EventListener& listener, Gain gain, WriterFactory* destination)
: output(std::move(output))
, stream(Stream::Create())
, writer(destination ? destination->CreateInput(*this) : this->output->CreateWriter(*this))
, listener(listener)
, url(url)
, gain(gain)
, drain(drain)
{
}

Player::~Player() = default;

void Player::Play() {
    auto idle = State::Idle;
    this->state.compare_exchange_strong(idle, State::Playing);
    this->state.notify_one();
}

void Player::RequestStop(Drain drain) {
    this->drain.store(drain);
    if (drain == Drain::No) {
        this->writer->Revoke();
    }
    this->state.store(State::Quit);
    this->state.notify_one();
    this->writer->Wake();
    this->stream->Interrupt();
}

double Player::GetPosition() const {
    const auto seek = this->seekToPosition.load();
    const auto position = seek >= 0 ? seek : this->writer->GetPosition().value_or(this->currentPosition.load());
    return std::max(0.0, round(position));
}

bool Player::SetPosition(double seconds) {
    const auto duration = this->GetDuration();
    if (duration > 0.0) {
        seconds = std::min(seconds, duration);
    }
    {
        std::lock_guard lock(this->mixPointMutex);
        if (!this->acceptingSeeks || this->Exited()) {
            return false;
        }
        this->seekToPosition.store(std::max(0.0, seconds));
        if (this->streamState != StreamState::Buffering) {
            this->stream->SetSeekPending(true);
        }
        this->pendingMixPoints.splice(this->pendingMixPoints.begin(), this->processedMixPoints);
    }
    this->writer->Wake();
    return true;
}

/* both players have reported Buffered before the transport compares formats. */
bool Player::CanMixWith(const Player& other) const {
    return this->bufferedFormat.sample_rate &&
        this->bufferedFormat.sample_rate == other.bufferedFormat.sample_rate &&
        this->bufferedFormat.channels == other.bufferedFormat.channels &&
        this->bufferedFormat.channel_layout == other.bufferedFormat.channel_layout;
}

void Player::AddMixPoint(int id, double time, MixPointPosition position) {
    std::lock_guard lock(this->mixPointMutex);
    this->pendingMixPoints.push_back({
        .id = id,
        .time = time,
        .position = position,
    });
}

bool Player::HasCapability(Capability capability) const {
    return (this->capabilities.load() & static_cast<int>(capability)) != 0;
}

bool Player::WaitForBuffers(bool interruptForSeek) {
    for (;;) {
        this->writer->ProcessCompletions();
        if (interruptForSeek && !this->playbackFailed && !this->Exited() && this->HasPendingSeek()) {
            return false;
        }
        if (!this->writer->HasPending()) {
            return true;
        }
        this->writer->WaitForReturnedBuffer();
    }
}

void Player::Run() {
#ifdef WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
#endif

    auto prewarm = [this]() {
        mc_audio_format format = MC_AUDIO_FORMAT_DEFAULT;
        if (this->stream->GetInitialFormat(format)) {
            const auto result = this->writer->PrewarmOutput(format, 2048);
            if (result != MC_OK && result != MC_ERROR_CANCELLED) {
                this->FailPlayback(result, "output preparation");
            }
        }
    };

    const bool opened = this->stream->OpenDecoder(this->url, this->output.get());
    // Give the endpoint the network prefetch interval to settle. Idle players
    // may prefetch the next track, but must wait for Play before preparing output.
    const bool prewarmed = opened && this->state.load() == State::Playing;
    if (prewarmed) {
        prewarm();
    }
    if (opened && !this->Exited() && !this->playbackFailed && this->stream->Prebuffer()) {
        /* controls read snapshots while the worker may be blocked in the decoder. */
        this->stream->GetInitialFormat(this->bufferedFormat);
        this->duration.store(this->stream->GetDuration());
        this->capabilities.store(this->stream->GetCapabilities());
        if (!this->Exited()) {
            this->streamState = StreamState::Buffered;
            this->listener.OnPlayerBuffered(this);
        }
        this->state.wait(State::Idle);
        if (!prewarmed && !this->Exited()) {
            prewarm();
        }
        for (;;) {
            this->WriteTrack();
            if (!this->playbackFailed && !this->Exited() && !this->HasPendingSeek()) {
                this->streamState = StreamState::AlmostDone;
                this->listener.OnPlayerStreamEof(this);
            }

            /* decoded EOF can precede the audible tail. a seek still belongs
            to this track until its final decision closes admission below. */
            if (!this->WaitForBuffers(true)) {
                continue;
            }
            if (this->drain.load() == Drain::Yes) {
                const auto result = this->writer->Drain();
                if (result != MC_OK && result != MC_ERROR_CANCELLED) {
                    this->FailPlayback(result);
                }
            }
            {
                std::lock_guard lock(this->mixPointMutex);
                if (!this->playbackFailed && !this->Exited() && this->HasPendingSeek()) {
                    continue;
                }
                /* SetPosition uses the same lock: either the worker restarts
                for an accepted seek, or the caller observes closed admission. */
                this->acceptingSeeks = false;
            }
            break;
        }
    }
    else {
        {
            std::lock_guard lock(this->mixPointMutex);
            this->acceptingSeeks = false;
        }
        if (!this->Exited() && !this->playbackFailed) {
            this->streamState = StreamState::OpenFailed;
            this->listener.OnPlayerFailed(this, StreamState::OpenFailed);
        }
    }

    this->stream->WaitForReadAhead();
    if (!this->playbackFailed && !this->Exited() && this->streamState != StreamState::OpenFailed) {
        this->streamState = StreamState::Finished;
        this->listener.OnPlayerFinished(this);
    }
    this->state.store(State::Quit);
    this->streamState = StreamState::Stopped;
    this->listener.OnPlayerStopped(this);
}

void Player::WriteTrack() {
    const float gain = playbackGain(this->gain.preamp * this->gain.gain, this->gain.peak, this->gain.peakValid);
    Buffer* buffer = nullptr;

    while (!this->Exited()) {
        this->writer->ProcessCompletions();
        if (this->playbackFailed || this->Exited()) {
            break;
        }

        if (this->HasPendingSeek()) {
            if (buffer) {
                this->ReturnUnusedBuffer(buffer);
                buffer = nullptr;
            }
            const auto reset = this->writer->ResetForSeek();
            if (reset != MC_OK) {
                this->FailPlayback(reset);
                break;
            }
            this->WaitForBuffers();
            if (this->Exited() || this->playbackFailed) {
                break;
            }

            /* keep the source wakeup set until the old read returns. stop
            and newer seeks must still be able to reach the decoder. */
            this->stream->WaitForReadAhead();
            if (this->Exited()) {
                break;
            }

            /* take the request and clear its wakeup together. a second
            request for the same position must still wake a blocked seek. */
            double seek;
            double previousPosition;
            {
                std::lock_guard lock(this->mixPointMutex);
                seek = this->seekToPosition.load();

                /* output is empty and the decoder can block on I/O. keep
                `GetPosition()` at the requested time across that handoff. */
                previousPosition = this->currentPosition.exchange(seek);
                this->seekToPosition.store(-1.0);
                this->stream->SetSeekPending(false);
            }
            const auto actual = this->stream->SetPosition(seek);
            this->currentPosition.store(actual >= 0 ? actual : previousPosition);
            if (this->HasPendingSeek()) {
                continue;
            }
            if (actual >= 0) {
                if (this->streamState == StreamState::AlmostDone && !this->Exited()) {
                    this->streamState = StreamState::Playing;
                    this->listener.OnPlayerStarted(this);
                }
            }
            else {
                musik::debug::warning(TAG, "decoder could not seek to " + std::to_string(seek) + " seconds");
            }
        }

        if (!buffer) {
            buffer = this->stream->GetNextPlaybackBuffer();
            if (!buffer) {
                /* stop may have interrupted a blocked decode. leave accepted
                audio on the device when the caller requested a drain. */
                if (this->Exited()) {
                    break;
                }
                const auto status = this->stream->DecodeStatus();
                if ((status == MC_OK || status == MC_ERROR_BUSY) && this->HasPendingSeek()) {
                    continue;
                }
                if (status != MC_OK) {
                    this->FailPlayback(status, "audio processing", StreamState::OpenFailed);
                    break;
                }
                if (this->stream->Eof()) {
                    break;
                }
                this->writer->WaitForReturnedBuffer();
                continue;
            }
            this->CheckMixPoint(buffer->Position(), MixPointPosition::Decoded);
            if (gain != 1.0f) {
                float* samples = buffer->BufferPointer();
                for (long i = 0; i < buffer->Samples(); ++i) {
                    samples[i] *= gain;
                }
            }
        }

        /* a stop or seek may have arrived during a network read. the writer
        also checks retirement under the device lock before admitting a block. */
        if (this->Exited() || this->seekToPosition.load() >= 0) {
            continue;
        }
        const auto result = this->writer->TryQueueAudioBuffer(*buffer);
        if (result == MC_OK) {
            buffer = nullptr;
        }
        else if (result == MC_ERROR_QUEUE_FULL) {
            this->writer->WaitForQueueSpace();
        }
        else {
            this->FailPlayback(result);
            break;
        }
    }

    if (buffer) {
        this->ReturnUnusedBuffer(buffer);
    }
}

void Player::ReturnUnusedBuffer(Buffer* buffer) {
    this->stream->RecycleBuffer(buffer);
}

/* cancelled buffers return storage without advancing playback or showing
visualizer frames that the output discarded. this runs on the player worker. */
void Player::CompleteBuffer(Buffer* buffer, mc_result outcome) {
    this->ReturnUnusedBuffer(buffer);
    if (outcome == MC_OK) {
        this->OnOutputProgress();
    }
    else {
        if (outcome != MC_ERROR_CANCELLED) {
            this->FailPlayback(outcome);
        }
    }
}

/* a decoder or output failure ends playback once. stop returns any
remaining tokens before the worker waits, and prevents false EOF/auto-advance. */
void Player::FailPlayback(mc_result status, const char* operation, StreamState failure) {
    if (this->playbackFailed) {
        return;
    }
    this->playbackFailed = true;
    this->stream->Interrupt();
    const auto stopped = this->writer->StopAfterFailure();
    if (stopped != MC_ERROR_CANCELLED && !this->Exited()) {
        musik::debug::error(TAG, std::string(operation) + " failed (" + std::to_string(status) + ")");
        this->streamState = failure;
        this->listener.OnPlayerFailed(this, failure);
    }
}

void Player::OnOutputProgress() {
    if (const auto audible = this->writer->GetPosition()) {
        this->currentPosition.store(*audible);
    }
    if (!this->Exited()) {
        if (!this->notifiedStarted) {
            this->streamState = StreamState::Playing;
            this->notifiedStarted = true;
            this->listener.OnPlayerStarted(this);
        }
        this->CheckMixPoint(this->currentPosition.load(), MixPointPosition::Audible);
    }
}

void Player::CheckMixPoint(double seconds, MixPointPosition position) {
    std::list<MixPoint> hit;
    {
        std::lock_guard lock(this->mixPointMutex);
        if (this->Exited() || this->HasPendingSeek()) {
            return;
        }
        for (auto it = this->pendingMixPoints.begin(); it != this->pendingMixPoints.end();) {
            if (it->position == position && seconds >= it->time) {
                hit.push_back(*it);
                this->processedMixPoints.splice(this->processedMixPoints.end(), this->pendingMixPoints, it++);
            }
            else {
                ++it;
            }
        }
    }
    for (const auto& point : hit) {
        this->listener.OnPlayerMixPoint(this, point.id, point.time);
    }
}
