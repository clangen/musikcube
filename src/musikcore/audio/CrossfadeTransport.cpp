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
#include <musikcore/common/Contract.h>

#include <musikcore/debug.h>
#include <musikcore/audio/CrossfadeTransport.h>
#include <musikcore/audio/Outputs.h>
#include <algorithm>

#define END_OF_TRACK_MIXPOINT 1001

using namespace musik::core::audio;
using namespace musik::core::sdk;

static std::string TAG = "CrossfadeTransport";

CrossfadeTransport::CrossfadeTransport()
: playbackState(PlaybackState::Stopped)
, output(outputs::SelectedOutput())
, crossfader(std::make_shared<Crossfader>(this->output))
, active(*this)
, next(*this)
, volume(1.0)
, muted(false) {
}

CrossfadeTransport::~CrossfadeTransport() {
    this->Destroy();
}

void CrossfadeTransport::Destroy() {
    if (this->destroyed.exchange(true)) {
        return;
    }
    this->playbackWorkers.Close();

    this->Stop();
    this->crossfader.reset();
    this->output.reset();
}

PlaybackState CrossfadeTransport::GetPlaybackState() {
    Lock lock(this->stateMutex);
    return this->playbackState;
}

StreamState CrossfadeTransport::GetStreamState() {
    Lock lock(this->stateMutex);
    return this->activePlayerState;
}

StreamId CrossfadeTransport::PrepareNextTrack(const std::string& uri, Gain gain) {
    Lock lock(this->stateMutex);
    musik::contract::Assert(!this->destroyed.load(), "preparing a destroyed transport");
    this->nextStreamId = uri.empty() ? StreamId {} : StreamId::New();
    this->next.Reset(uri, gain);
    return this->nextStreamId;
}

bool CrossfadeTransport::CancelNextTrack(StreamId stream) {
    Lock lock(this->stateMutex);
    if (this->activeStreamId == stream) {
        return false;
    }
    if (this->nextStreamId == stream) {
        this->next.Reset();
        this->nextStreamId = {};
    }
    return true;
}

StreamId CrossfadeTransport::Start(const std::string& uri, Gain gain, StartMode mode) {
    Lock lock(this->stateMutex);
    musik::contract::Assert(!this->destroyed.load(), "starting a destroyed transport");
    musik::debug::info(TAG, "trying to play " + uri);
    this->intent = mode == StartMode::Immediate ? Intent::Play : Intent::Prepare;

    /* an explicit start is a new stream even if the prepared URI matches.
    only the automatic handoff promotes the prepared player. */
    this->RetireActive(mode == StartMode::Immediate);
    this->activeStreamId = StreamId::New();
    this->active.Reset(uri, gain);
    this->next.Stop();
    if (this->active.player) {
        this->RaiseStreamEvent(StreamState::Buffering, this->active.player.get());
    }
    if (auto tail = this->retiring.lock(); tail && !this->active.started) {
        this->FadeWhileOpening(std::move(tail));
    }
    return this->activeStreamId;
}

std::string CrossfadeTransport::Uri() {
    Lock lock(this->stateMutex);
    auto const player = this->active.player;
    return player ? player->GetUrl() : "";
}

void CrossfadeTransport::ReloadOutput() {
    Lock lock(this->stateMutex);
    this->Stop();
    this->output = outputs::SelectedOutput();
    this->crossfader = std::make_shared<Crossfader>(this->output);
    this->output->SetVolume(this->muted ? 0.0 : this->volume.load());
}

void CrossfadeTransport::Stop() {
    Lock lock(this->stateMutex);
    this->ClearTail();
    this->crossfader->Clear();
    this->active.Stop();
    this->next.Stop();
    this->output->Stop();

    this->SetPlaybackState(PlaybackState::Stopped);
}

mc_result CrossfadeTransport::Pause() {
    Lock lock(this->stateMutex);
    if (!this->active.player) {
        return MC_ERROR_NOT_FOUND;
    }
    const auto result = this->output->Pause();
    if (result == MC_OK) {
        this->intent = Intent::Pause;
        this->SetPlaybackState(PlaybackState::Paused);
    }
    return result;
}

mc_result CrossfadeTransport::Resume() {
    Lock lock(this->stateMutex);
    if (!this->active.player) {
        return MC_ERROR_NOT_FOUND;
    }
    const auto result = this->output->Resume();
    if (result == MC_OK) {
        this->intent = Intent::Play;
        this->active.Play();
        this->SetPlaybackState(PlaybackState::Playing);
    }
    return result;
}

double CrossfadeTransport::Position() {
    Lock lock(this->stateMutex);

    if (this->active.player) {
        return this->active.player->GetPosition();
    }

    return 0;
}

void CrossfadeTransport::SetPosition(double seconds) {
    Lock lock(this->stateMutex);
    if (!this->active.player || !this->active.player->SetPosition(seconds)) {
        return;
    }

    this->ClearTail();
    this->crossfader->Clear();
    if (this->intent == Intent::Pause) {
        this->intent = Intent::Play;
        this->active.Start();
    }
    /* restoring a prepared queue entry also sets its saved position. it
    stays ready for an explicit Play, including when the open is still pending. */
    if (this->intent == Intent::Play) {
        this->SetPlaybackState(PlaybackState::Playing);
    }
    this->TimeChanged.Publish(seconds);
}

double CrossfadeTransport::GetDuration() {
    Lock lock(this->stateMutex);
    return this->active.player ? this->active.player->GetDuration() : -1.0f;
}

bool CrossfadeTransport::IsMuted() noexcept {
    return this->muted;
}

void CrossfadeTransport::SetMuted(bool muted) {
    Lock lock(this->stateMutex);
    if (this->muted != muted) {
        this->muted = muted;

        this->output->SetVolume(muted ? 0.0 : this->volume.load());
        this->VolumeChanged.Publish();
    }
}

double CrossfadeTransport::Volume() noexcept {
    return this->volume;
}

void CrossfadeTransport::SetVolume(double volume) {
    const double oldVolume = this->volume;
    volume = std::max(0.0, std::min(1.0, volume));

    {
        Lock lock(this->stateMutex);
        this->volume = volume;
        this->output->SetVolume(volume);
    }

    if (oldVolume != this->volume) {
        this->SetMuted(false);
        this->VolumeChanged.Publish();
    }
}

void CrossfadeTransport::OnPlayerBuffered(Player* player) {
    {
        Lock lock(this->stateMutex);
        if (this->destroyed.load()) {
            return;
        }

        const auto duration = player->GetDuration();
        const auto fadeSeconds = this->crossfader->DurationSeconds();
        const bool canFade = player->HasCapability(Capability::Prebuffer) &&
            duration > fadeSeconds * 4;
        if (canFade) {
            player->AddMixPoint(END_OF_TRACK_MIXPOINT, duration - fadeSeconds, Player::MixPointPosition::Decoded);
        }

        if (player == this->active.player.get()) {
            this->active.canFade = canFade;
            this->RaiseStreamEvent(StreamState::Buffered, player);
            if (this->intent == Intent::Play && !this->active.started) {
                this->active.Start();
            }
            else if (this->intent == Intent::Prepare) {
                this->SetPlaybackState(PlaybackState::Prepared);
            }
        }
        else if (player == this->next.player.get()) {
            this->next.canFade = canFade;
        }
    }
}

void CrossfadeTransport::OnPlayerStarted(Player* player) {
    Lock lock(this->stateMutex);
    if (!this->destroyed.load() && player == this->active.player.get()) {
        this->RaiseStreamEvent(StreamState::Playing, player);
        /* a completion already in flight can arrive after Pause returned. */
        if (this->intent == Intent::Play) {
            this->SetPlaybackState(PlaybackState::Playing);
        }
    }
}

void CrossfadeTransport::OnPlayerFinished(Player* player) {
    Lock lock(this->stateMutex);
    if (player != this->active.player.get() && player != this->next.player.get()) {
        return;
    }
    this->RaiseStreamEvent(StreamState::Finished, player);

    /* in normal situations OnPlayerMixPoint will deal with the stream switch over,
    but it will not if (1) the stream is too short and there is no mixpoint, or (2)
    the decoder reports an incorrect track duration so the mixpoint is never hit. in
    these cases we need to switch things over manually. if OnPlayerMixPoint is called,
    the old player has already left both selections and its callback is ignored. */
    this->active.StopIf(player);
    this->next.StopIf(player);

    if (this->next.player) {
        this->activeStreamId = this->nextStreamId;
        this->next.TransferTo(this->active);
        if (this->intent == Intent::Play) {
            this->active.Start();
        }
    }
    else {
        this->Stop();
    }
}

void CrossfadeTransport::OnPlayerFailed(Player* player, StreamState failure) {
    Lock lock(this->stateMutex);
    if (player == this->active.player.get()) {
        /* publish failure while this player is still selected, and stop it
        before a replacement Start can publish a different active player. */
        this->RaiseStreamEvent(failure, player);
        this->Stop();
    }
    else if (player == this->next.player.get()) {
        /* failure prebuffering the next source must not stop audible audio. */
        if (this->nextStreamId) {
            this->StreamEvent.Publish(failure, player->GetUrl(), this->nextStreamId);
        }
        this->next.Reset();
    }
}

void CrossfadeTransport::OnPlayerStopped(Player* player) {
    this->RaiseStreamEvent(StreamState::Destroyed, player);
}

void CrossfadeTransport::OnPlayerMixPoint(Player* player, int id, double time) {
    Lock lock(this->stateMutex);
    /* a queued seek can overtake this notification after the worker has
    detected the old mix point. let it seek before starting the next track. */
    if (id != END_OF_TRACK_MIXPOINT || player != this->active.player.get() || player->HasPendingSeek()) {
        return;
    }
    if (this->next.IsEmpty()) {
        this->crossfader->FadeOut(*player);
        return;
    }
    if (!this->next.canFade || !player->CanMixWith(*this->next.player)) {
        return;
    }
    this->RetireActive(true);
    this->activeStreamId = this->nextStreamId;
    this->next.TransferTo(this->active);
    if (this->intent == Intent::Play) {
        this->active.Start();
    }
}

void CrossfadeTransport::FadeWhileOpening(Player::Shared track) {
    this->crossfader->FadeOut(*track);
    /* a decoder read or device write may block before another frame is mixed.
    interrupt both at the deadline even if playback has made no progress. */
    const auto end = std::chrono::steady_clock::now() +
        std::chrono::duration<double>(this->crossfader->DurationSeconds());
    this->retirementDeadline = std::jthread([track = std::move(track), device = this->output, end](std::stop_token cancel) {
        std::mutex mutex;
        std::unique_lock lock(mutex);
        std::condition_variable_any changed;
        changed.wait_until(lock, cancel, end, [] { return false; });
        if (!cancel.stop_requested()) {
            track->RequestStop();
            device->Stop();
        }
    });
}

void CrossfadeTransport::ClearTail() {
    this->retirementDeadline = {};
    if (auto tail = this->retiring.lock()) {
        tail->RequestStop();
    }
    this->retiring.reset();
}

void CrossfadeTransport::RetireActive(bool overlap) {
    this->ClearTail();
    if (overlap && this->active.started && this->active.canFade && this->playbackState != PlaybackState::Paused) {
        this->RaiseStreamEvent(StreamState::Destroyed, this->active.player.get());
        this->retiring = this->active.player;
        this->active.player.reset();
        this->active.started = this->active.canFade = false;
    }
    else if (this->active.player) {
        this->active.Stop();
        this->output->FlushForReplacement();
    }
}

void CrossfadeTransport::SetPlaybackState(PlaybackState state) {
    bool changed = false;
    StreamId streamId;

    {
        Lock lock(this->stateMutex);
        streamId = this->activeStreamId;
        changed = (this->playbackState != state);
        this->playbackState = static_cast<PlaybackState>(state);
    }

    if (changed) {
        this->PlaybackEvent.Publish(state, streamId);
    }
}

void CrossfadeTransport::RaiseStreamEvent(StreamState type, Player const* player) {
    bool eventIsFromActivePlayer = false;
    StreamId streamId;
    {
        Lock lock(this->stateMutex);
        streamId = this->activeStreamId;
        eventIsFromActivePlayer = (player == this->active.player.get());
        if (eventIsFromActivePlayer) {
            this->activePlayerState = static_cast<StreamState>(type);
        }
    }

    if (eventIsFromActivePlayer) {
        this->StreamEvent.Publish(type, player->GetUrl(), streamId);
    }
}

CrossfadeTransport::PlayerContext::PlayerContext(
    CrossfadeTransport& transport) noexcept
: started(false)
, canFade(false)
, player(nullptr)
, transport(transport) {
}

void CrossfadeTransport::PlayerContext::StopIf(Player const* player) {
    if (player == this->player.get()) {
        this->Stop();
    }
}

void CrossfadeTransport::PlayerContext::Reset() {
    this->Reset("", Gain());
}

void CrossfadeTransport::PlayerContext::Reset(
    const std::string& url,
    Gain gain)
{
    if (this->player) {
        this->Stop();
    }

    this->canFade = this->started = false;
    if (!url.empty()) {
        /* keep the same duration for both decks until playback stops. a buffered
        player already has a mix point scheduled using that duration. */
        if (!this->transport.active.player && !this->transport.next.player && this->transport.retiring.expired()) {
            this->transport.crossfader->LoadDuration();
        }
        this->player = this->transport.playbackWorkers.Start(std::make_unique<Player>(
            url, this->transport.output, Player::Drain::Yes, static_cast<Player::EventListener&>(this->transport),
            gain, this->transport.crossfader.get()));
    }
}

void CrossfadeTransport::PlayerContext::TransferTo(PlayerContext& to) noexcept {
    to.player = std::move(this->player);
    to.canFade = this->canFade;
    to.started = this->started;

    this->started = this->canFade = false;
}

void CrossfadeTransport::PlayerContext::Start() {
    if (this->player) {
        if (!this->started && this->player->GetStreamState() != StreamState::Buffered) {
            return;
        }
        /* join an expired stop before reopening the shared device. */
        this->transport.retirementDeadline = {};
        if (this->transport.output->Resume() != MC_OK) {
            this->transport.OnPlayerFailed(this->player.get(), StreamState::OutputFailed);
            return;
        }
        this->Play();
    }
}

void CrossfadeTransport::PlayerContext::Play() {
    if (this->started) {
        this->player->Play();
        return;
    }
    if (this->player->GetStreamState() != StreamState::Buffered) {
        return;
    }
    this->started = true;
    auto previous = this->transport.retiring.lock();
    if (previous && this->canFade && previous->CanMixWith(*this->player)) {
        this->transport.crossfader->StartTransition(*previous, *this->player);
    }
    else if (previous) {
        this->transport.ClearTail();
        this->transport.output->FlushForReplacement();
    }
    else if (this->canFade) {
        this->transport.crossfader->FadeIn(this->player.get());
    }
    this->player->Play();
}

void CrossfadeTransport::PlayerContext::Stop() {
    if (this->player) {
        this->transport.RaiseStreamEvent(StreamState::Destroyed, this->player.get());
        this->player->RequestStop();
    }

    this->canFade = this->started = false;
    this->player = nullptr;
}

bool CrossfadeTransport::PlayerContext::IsEmpty() noexcept {
    return !this->player;
}
