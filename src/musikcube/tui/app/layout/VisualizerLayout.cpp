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

#include <stdafx.h>

#include "VisualizerLayout.h"

#include <app/util/Messages.h>
#include <app/util/SettingKeys.h>
#include <musikcore/log.hpp>
#include <musikcore/visualizer.hpp>

#include <algorithm>
#include <array>
#include <chrono>

using namespace musik::cube;
using namespace musik::core;
using namespace cursespp;

namespace {
    using Clock = std::chrono::steady_clock;
    constexpr std::array names { "Spectrum", "Ridgeline", "Phosphor", "Nightfall", "Galleria" };
    const auto viewKeys = "1-" + std::to_string(names.size());
    static_assert(names.size() == static_cast<size_t>(visualizer::Mode::Count));
}

VisualizerLayout::VisualizerLayout(api::Context& context)
: context(context)
, playback(context.GetPlayback())
, surface(std::make_shared<RawOutputWindow>()) {
    this->AddWindow(this->surface);
    const auto saved = this->settings.GetString(prefs::keys::LastIntegratedVisualizer);
    const auto found = std::find(names.begin(), names.end(), saved);
    this->mode = found == names.end() ? 0 : found - names.begin();
}

void VisualizerLayout::SetShortcutsWindow(ShortcutsWindow* shortcuts) {
    this->shortcuts = shortcuts;
    if (shortcuts) {
        shortcuts->AddShortcut(viewKeys, _TSTR("visualizer_view"));
        shortcuts->AddShortcut("h", _TSTR("visualizer_hide"));
        shortcuts->AddShortcut("ESC", _TSTR("button_close"));
        this->UpdateStatus();
    }
}

void VisualizerLayout::UpdateStatus() {
    if (this->shortcuts) {
        this->shortcuts->SetStatus(" " + std::to_string(this->mode + 1) + " " + names[this->mode],
            Color::ShortcutRowDefault);
    }
}

void VisualizerLayout::Show() {
    /* curses calls `Show()` again when it creates or resizes a panel.
    keep one registration for the whole visit to this layout. */
    if (!this->listener) {
        const auto background = this->settings.GetBool(prefs::keys::VisualizerBlackBackground, false)
            ? Color::BlackBackground
            : Color::ContentColorDefault;
        this->surface->SetContentColor(background);
        this->surface->SetFocusedContentColor(background);
        this->Select(this->mode);
        this->listener = this->playback.RegisterListener(
            [this](const auto&) {
                this->UpdateCapture();
            },
            { MC_PLAYBACK_CHANGED_STATE, MC_PLAYBACK_CHANGED_TARGET });
        this->UpdateCapture();
    }
    LayoutBase::Show();
}

void VisualizerLayout::Hide() {
    this->Remove(Refresh);
    this->listener.reset();
    this->SetCapture(false);
    LayoutBase::Hide();
}

bool VisualizerLayout::IsFullScreen() const {
    return this->fullScreen;
}

void VisualizerLayout::SetFullScreen(bool enabled) {
    this->fullScreen = enabled;
}

bool VisualizerLayout::KeyPress(const std::string& key) {
    if (key.size() == 1 && key.front() >= '1' && key.front() < '1' + (int) names.size()) {
        this->Select(key.front() - '1');
    }
    else if (key == "KEY_LEFT" || key == "KEY_RIGHT" || key == viewKeys) {
        this->Select((this->mode + (key == "KEY_LEFT" ? names.size() - 1 : 1)) % names.size());
    }
    else if (key == " ") {
        this->Broadcast(message::TogglePause);
        return true;
    }
    else {
        return LayoutBase::KeyPress(key);
    }
    this->Redraw();
    return true;
}

void VisualizerLayout::ProcessMessage(runtime::IMessage& message) {
    if (message.Type() == Refresh) {
        this->DrawFrame();
    }
    else {
        LayoutBase::ProcessMessage(message);
    }
}

void VisualizerLayout::OnRedraw() {
    this->surface->MoveAndResize(0, 0, this->GetContentWidth(), this->GetContentHeight());
    this->DrawFrame();
}

void VisualizerLayout::DrawFrame() {
    if (!this->surface->IsVisible()) {
        return;
    }

    /* the message queue wakes the host for each frame while the layout is visible. */
    this->Debounce(Refresh, 0, 0, 33);
    std::array<float, MC_VISUALIZER_SPECTRUM_BINS> bins;
    uint32_t rate = 0;
    if (this->capturing &&
        mc_visualizer_read_spectrum(this->context.Get(), bins.data(), bins.size(), &rate) == MC_ERROR_BUSY)
    {
        /* feeding silence during a contested read would invent a beat on the next frame. */
        return;
    }

    const auto elapsed = std::chrono::duration<double>(Clock::now() - this->started).count();
    const auto cells = this->renderer.Draw(static_cast<visualizer::Mode>(this->mode), this->surface->GetContentWidth(),
        this->surface->GetContentHeight(), elapsed, rate ? std::span<const float>(bins) : std::span<const float>(),
        rate);
    this->surface->Draw(cells);
}

void VisualizerLayout::Select(size_t index) {
    if (this->mode != index) {
        this->mode = index;
        this->UpdateStatus();
    }
    this->settings.Write({
        api::Setting(prefs::keys::LastVisualizer.c_str(), ""),
        api::Setting(prefs::keys::LastIntegratedVisualizer.c_str(), names[index]),
    });
}

void VisualizerLayout::UpdateCapture() {
    const auto state = this->playback.State();
    const bool playing = state && state->transport_state == MC_PLAYBACK_PLAYING &&
        this->playback.Status().destination == MC_PLAYBACK_DESTINATION_LOCAL;
    this->SetCapture(playing);
}

void VisualizerLayout::SetCapture(bool enabled) {
    if (this->capturing == enabled) {
        return;
    }
    if (mc_visualizer_set_spectrum_enabled(this->context.Get(), enabled) == MC_OK) {
        this->capturing = enabled;
    }
    else {
        api::WriteLog(MC_LOG_ERROR, "Visualizer", "Could not update spectrum capture.");
    }
}
