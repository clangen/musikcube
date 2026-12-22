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

#include <musikcore/audio/Output.h>
#include <musikcore/audio/PlaybackTypes.h>

#include <atomic>
#include <list>
#include <memory>
#include <mutex>

namespace musik { namespace core { namespace audio {

    class Stream;

    /* decodes one track and sends its samples to an output. a URI player or
    library transport can select another track while this one returns its last
    buffers to the decoder. */
    class Player : private Writer::CompletionSink {
    public:
        using Shared = std::shared_ptr<Player>;

        enum class Drain { No, Yes };

        /* audible markers follow the device. a mixer needs its marker before
        the decoder hands those samples to its writer. */
        enum class MixPointPosition { Audible, Decoded };

        struct Gain {
            float preamp = 1.0f;
            float gain = 1.0f;
            float peak = 1.0f;
            bool peakValid = false;
        };

        /* identify the sending track so the listener can ignore late events
        from a track it has already replaced. */
        struct EventListener {
            virtual ~EventListener() = default;
            virtual void OnPlayerBuffered(Player*) {}
            virtual void OnPlayerStarted(Player*) {}
            virtual void OnPlayerStreamEof(Player*) {}
            virtual void OnPlayerFinished(Player*) {}
            virtual void OnPlayerFailed(Player*, StreamState) {}
            virtual void OnPlayerStopped(Player*) {}
            virtual void OnPlayerMixPoint(Player*, int, double) {}
        };

        /* a transport can give each player an input on a shared mixer. */
        struct WriterFactory {
            virtual ~WriterFactory() = default;
            virtual std::unique_ptr<Writer> CreateInput(Player&) = 0;
        };

        Player(const std::string& url, std::shared_ptr<Output> output, Drain drain,
            EventListener& listener, Gain gain, WriterFactory* destination = nullptr);
        ~Player();

        void Play();
        void RequestStop(Drain drain = Drain::No);

        double GetPosition() const;
        /* reject once the worker has committed its terminal decision. */
        bool SetPosition(double seconds);
        bool HasPendingSeek() const { return this->seekToPosition.load() >= 0; }
        double GetDuration() const { return this->duration.load(); }

        bool CanMixWith(const Player& other) const;
        void AddMixPoint(int id, double time, MixPointPosition position = MixPointPosition::Audible);
        bool HasCapability(musik::core::audio::Capability capability) const;

        const std::string& GetUrl() const { return this->url; }
        musik::core::audio::StreamState GetStreamState() const { return this->streamState.load(); }

    private:
        friend class PlaybackWorkers;
        friend class Crossfader;

        enum class State { Idle, Playing, Quit };

        struct MixPoint {
            int id;
            double time;
            MixPointPosition position;
        };

        void Run();
        void WriteTrack();
        void CheckMixPoint(double seconds, MixPointPosition position);
        bool WaitForBuffers(bool interruptForSeek = false);
        void ReturnUnusedBuffer(Buffer* buffer);
        void CompleteBuffer(Buffer* buffer, mc_result outcome) override;
        void OnOutputProgress();
        void FailPlayback(mc_result status, const char* operation = "output", StreamState failure = StreamState::OutputFailed);
        bool Exited() const { return this->state.load() == State::Quit; }

        const std::shared_ptr<Output> output;
        const std::shared_ptr<Stream> stream;
        std::unique_ptr<Writer> writer;
        EventListener& listener;
        const std::string url;
        const Gain gain;

        std::atomic<State> state { State::Idle };
        std::atomic<musik::core::audio::StreamState> streamState { musik::core::audio::StreamState::Buffering };
        std::atomic<Drain> drain;
        std::atomic<double> duration { -1.0 };
        mc_audio_format bufferedFormat = MC_AUDIO_FORMAT_DEFAULT;
        std::atomic<int> capabilities { 0 };
        std::atomic<double> currentPosition { 0.0 };
        std::atomic<double> seekToPosition { -1.0 };

        std::mutex mixPointMutex;
        bool acceptingSeeks = true;
        std::list<MixPoint> pendingMixPoints;
        std::list<MixPoint> processedMixPoints;

        /* only Run and the completions it dispatches touch these fields. */
        bool notifiedStarted = false;
        bool playbackFailed = false;
    };

} } }
