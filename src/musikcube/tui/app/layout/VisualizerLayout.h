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

#include <app/visualizer/Renderer.h>
#include <cursespp/ITopLevelLayout.h>
#include <cursespp/LayoutBase.h>
#include <cursespp/RawOutputWindow.h>
#include <musikcore/playback.hpp>
#include <musikcore/settings.hpp>

#include <chrono>
#include <optional>

namespace musik { namespace cube {
    class VisualizerLayout final : public cursespp::LayoutBase, public cursespp::ITopLevelLayout {
    public:
        explicit VisualizerLayout(core::api::Context& context);

        void Show() override;
        void Hide() override;
        void SetShortcutsWindow(cursespp::ShortcutsWindow* shortcuts) override;
        bool KeyPress(const std::string& key) override;
        void ProcessMessage(core::runtime::IMessage& message) override;
        bool IsFullScreen() const;
        void SetFullScreen(bool enabled);

    protected:
        void OnRedraw() override;

    private:
        static constexpr int Refresh = 1;

        void DrawFrame();
        void Select(size_t index);
        void UpdateStatus();
        void UpdateCapture();
        void SetCapture(bool enabled);

        core::api::Context& context;
        core::api::Playback playback;
        std::optional<core::api::Listener> listener;
        core::api::Settings settings { MC_SETTINGS_APPLICATION };
        visualizer::Renderer renderer;
        const std::chrono::steady_clock::time_point started { std::chrono::steady_clock::now() };
        cursespp::ShortcutsWindow* shortcuts { nullptr };
        std::shared_ptr<cursespp::RawOutputWindow> surface;
        bool capturing { false };
        bool fullScreen { false };
        size_t mode { 0 };
    };
} }
