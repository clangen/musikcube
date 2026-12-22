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
#include "GlobalHotkeys.h"
#include "Hotkeys.h"
#include "Messages.h"

#include <app/overlay/BrowseOverlays.h>
#include <app/overlay/EqualizerOverlay.h>
#include <app/overlay/VisualizerOverlay.h>

#include <cursespp/Window.h>
#include <musikcore/message.hpp>
#include <musikcore/visualizer.hpp>

using namespace musik::core;
using namespace musik::core::sdk;
using namespace musik::cube;

GlobalHotkeys::GlobalHotkeys(api::Context& musikcore)
: musikcore(musikcore)
, playback(musikcore.GetPlayback()) {}

GlobalHotkeys::~GlobalHotkeys() {

}

bool GlobalHotkeys::Handle(const std::string& kn) {
    if (Hotkeys::Is(Hotkeys::ToggleMute, kn)) {
        this->playback.Control(MC_PLAYBACK_TOGGLE_MUTE);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::TogglePause, kn)) {
        cursespp::Window::MessageQueue().Broadcast(runtime::Message::Create(nullptr, message::TogglePause));
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::VolumeUp, kn)) {
        this->playback.Control(MC_PLAYBACK_VOLUME_UP);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::VolumeDown, kn)) {
        this->playback.Control(MC_PLAYBACK_VOLUME_DOWN);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::Previous, kn)) {
        this->playback.Control(MC_PLAYBACK_PREVIOUS);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::Next, kn)) {
        this->playback.Control(MC_PLAYBACK_NEXT);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::SeekBack, kn)) {
        this->playback.Control(MC_PLAYBACK_SEEK_BACK);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::SeekForward, kn)) {
        this->playback.Control(MC_PLAYBACK_SEEK_FORWARD);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::SeekForwardProportional, kn)) {
        this->playback.Control(MC_PLAYBACK_SEEK_FORWARD_PROPORTIONAL);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::SeekBackProportional, kn)) {
        this->playback.Control(MC_PLAYBACK_SEEK_BACK_PROPORTIONAL);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::ToggleRepeat, kn)) {
        this->playback.Control(MC_PLAYBACK_TOGGLE_REPEAT);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::ToggleShuffle, kn)) {
        this->playback.Control(MC_PLAYBACK_TOGGLE_SHUFFLE);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::Stop, kn)) {
        this->playback.Control(MC_PLAYBACK_STOP);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::RescanMetadata, kn)) {
        BrowseOverlays::ShowIndexer(this->musikcore);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::ToggleVisualizer, kn) || Hotkeys::Is(Hotkeys::ToggleLastVisualizer, kn)) {
        if (api::HideVisualizer(this->musikcore) == MC_ERROR_NOT_FOUND) {
            const auto mode = Hotkeys::Is(Hotkeys::ToggleLastVisualizer, kn)
                ? VisualizerOverlay::Mode::LastUsed
                : VisualizerOverlay::Mode::Choose;
            VisualizerOverlay::Show(this->musikcore, mode);
        }
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::ShowEqualizer, kn)) {
        EqualizerOverlay::ShowOverlay(this->musikcore);
        return true;
    }

    return false;
}
