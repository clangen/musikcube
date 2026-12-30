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

#include "VisualizerOverlay.h"

#include <app/util/Messages.h>
#include <app/util/SettingKeys.h>
#include <cursespp/App.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <musikcore/message.hpp>
#include <musikcore/settings.hpp>
#include <musikcore/visualizer.hpp>

#include <algorithm>

using namespace musik::cube;
using namespace musik::core;
using namespace cursespp;

void VisualizerOverlay::Show(api::Context& musikcore, Mode mode) {
    const auto visualizers = api::ListVisualizers(musikcore);
    auto settings = api::Settings { MC_SETTINGS_APPLICATION };
    const auto last = settings.GetString(prefs::keys::LastVisualizer);
    const auto found = std::find(visualizers.begin(), visualizers.end(), last);
    const auto integrated = visualizers.size();
    /* built-in modes have their own key so translated labels never collide
    with a provider name. preserve the original indices of all providers. */
    const size_t selected = last.empty()
        ? integrated
        : (found == visualizers.end() ? 0 : static_cast<size_t>(found - visualizers.begin()));

    if (mode == Mode::LastUsed) {
        if (last.empty() && !settings.GetString(prefs::keys::LastIntegratedVisualizer).empty()) {
            Window::MessageQueue().Broadcast(runtime::Message::Create(nullptr, message::JumpToVisualizer));
            return;
        }
        if (found != visualizers.end() && api::ShowVisualizer(musikcore, selected) == MC_OK) {
            return;
        }
    }

    auto adapter = std::make_shared<SimpleScrollAdapter>();
    const auto title = _TSTR("visualizer_overlay_title");
    const auto label = _TSTR("visualizer_integrated");
    auto width = std::max(u8cols(title), u8cols(label));
    for (const auto& name : visualizers) {
        width = std::max(width, u8cols(name));
        adapter->AddEntry(name);
    }
    adapter->AddEntry(label);
    adapter->SetSelectable(true);

    auto dialog = std::make_shared<ListOverlay>();
    dialog->SetAdapter(adapter)
        .SetWidth(std::max(26, (int) width + 6))
        .SetTitle(title)
        .SetSelectedIndex(selected)
        .SetItemSelectedCallback(
            [&musikcore, adapter, settings, integrated](ListOverlay*, IScrollAdapterPtr, size_t index) mutable {
                if (index == integrated) {
                    Window::MessageQueue().Broadcast(runtime::Message::Create(nullptr, message::JumpToVisualizer));
                }
                else if (api::ShowVisualizer(musikcore, index) == MC_OK) {
                    settings.SetString(prefs::keys::LastVisualizer, adapter->StringAt(index));
                }
            });

    App::Overlays().Push(dialog);
}
