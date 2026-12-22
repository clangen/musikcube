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

#include <musikcore/audio/Player.h>
#include <musikcore/common/InternalSettingKeys.h>
#include <condition_variable>
#include <thread>
#include <array>

namespace musik { namespace core { namespace audio {

    /* decoder workers feed independent inputs. one render worker combines the
    inputs on a single frame timeline and owns all writes to the device. */
    class Crossfader final : public Player::WriterFactory,
                             public std::enable_shared_from_this<Crossfader>,
                             private Writer::CompletionSink {
    public:
        explicit Crossfader(std::shared_ptr<Output> output);
        ~Crossfader();

        std::unique_ptr<Writer> CreateInput(Player& player) override;
        void StartTransition(Player& outgoing, Player& incoming);
        void FadeIn(Player* player);
        void FadeOut(Player& player);
        void Clear();
        void LoadDuration();
        double DurationSeconds() const noexcept;

    private:
        class Input;

        Input& Port(Player& player);
        std::unique_ptr<Buffer>* FreeBuffer();
        float CurrentGain() const;
        void Wake();
        void Run(std::stop_token stop);
        void Mix(Buffer& block, std::unique_lock<std::mutex>& lock);
        mc_result Submit(Buffer& block);
        void CompleteBuffer(Buffer* buffer, mc_result status) override;

        std::shared_ptr<Output> output;
        Output::Writer writer;
        std::mutex mutex;
        std::condition_variable changed;
        std::mutex submission;
        Input* current = nullptr;
        Input* outgoing = nullptr;
        Input* deviceInput = nullptr;
        enum class Fade { None, In, Out };
        Fade fade = Fade::None;
        double durationSeconds = prefs::DefaultCrossfadeDurationMs / 1000.0;
        double fadeElapsed = 0;
        float initialGain = 1;
        std::array<std::unique_ptr<Buffer>, 4> buffers;
        std::jthread worker;
    };

} } }
