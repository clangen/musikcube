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
#include <musikcore/audio/PlaybackTypes.h>
#include <musikcore/audio/Player.h>
#include <musikcore/subscriptions.hpp>

namespace musik { namespace core { namespace audio {

    class ITransport {
        public:
            using Gain = Player::Gain;

            enum class StartMode : int {
                Immediate = 0, Wait = 1
            };

            api::Subscriptions<musik::core::audio::StreamState, std::string> StreamEvent;
            api::Subscriptions<musik::core::audio::PlaybackState> PlaybackEvent;
            api::Subscriptions<> VolumeChanged;
            api::Subscriptions<double> TimeChanged;

            struct Connections {
                decltype(StreamEvent)::Connection stream;
                decltype(PlaybackEvent)::Connection playback;
                decltype(VolumeChanged)::Connection volume;
                decltype(TimeChanged)::Connection time;
            };

            virtual ~ITransport() { }

            virtual void Start(const std::string& uri, Gain gain, StartMode mode) = 0;
            virtual void PrepareNextTrack(const std::string& uri, Gain gain) = 0;

            virtual std::string Uri() = 0;

            virtual void Stop() = 0;
            virtual void StopForReplacement() { this->Stop(); }
            virtual void FadeForShutdown() {}
            virtual void Destroy() = 0;
            virtual mc_result Pause() = 0;
            virtual mc_result Resume() = 0;

            virtual double Position() = 0;
            virtual void SetPosition(double seconds) = 0;

            virtual double Volume() = 0;
            virtual void SetVolume(double volume) = 0;

            virtual double GetDuration() = 0;

            virtual bool IsMuted() = 0;
            virtual void SetMuted(bool muted) = 0;

            virtual void ReloadOutput() = 0;

            virtual musik::core::audio::PlaybackState GetPlaybackState() = 0;
            virtual musik::core::audio::StreamState GetStreamState() = 0;
    };

} } }
