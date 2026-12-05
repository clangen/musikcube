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

#include <musikcore/plugin.h>
#include <musikcore/plugin/output.h>
#include <windows.h>

#include <memory>

namespace wasapi {
    class Renderer {
    public:
        virtual ~Renderer() = default;

        virtual mc_result Open(mc_string_view device) = 0;
        virtual mc_result Prepare(const mc_output_options& options) = 0;
        virtual HANDLE AudioEvent() const = 0;
        virtual bool NeedsAudioEvent() const = 0;
        virtual void OnAudioEvent(bool idle) = 0;
        virtual UINT32 QueueLimit() const = 0;
        virtual HRESULT Available(UINT32& frames) = 0;
        virtual mc_result Write(const float* pcm, UINT32 frames) = 0;
        virtual mc_result DrainStatus(bool paused, bool& done) = 0;
        virtual bool ReadTiming(mc_output_timing& snapshot, uint64_t generation) noexcept = 0;
        virtual mc_result Pause() = 0;
        virtual mc_result Resume() = 0;
        virtual mc_result Flush() = 0;
        virtual mc_result SetVolume(double value) = 0;
    };

    std::unique_ptr<Renderer> MakeSharedRenderer() noexcept;
    std::unique_ptr<Renderer> MakeExclusiveRenderer(const mc_plugin_host* host) noexcept;
}
