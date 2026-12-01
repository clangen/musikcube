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

#include <cursespp/OverlayBase.h>
#include <cursespp/TextLabel.h>
#include <cursespp/TextInput.h>
#include <cursespp/Checkbox.h>
#include <musikcore/context.hpp>
#include <musikcore/settings.hpp>

namespace musik { namespace cube {
    class RemoteLibrarySettingsLayout: public cursespp::OverlayBase, public sigslot::has_slots<>  {
        public:
            DELETE_COPY_AND_ASSIGNMENT_DEFAULTS(RemoteLibrarySettingsLayout)

            explicit RemoteLibrarySettingsLayout(musik::core::api::Context& musikcore);
            void Layout() override;
            bool KeyPress(const std::string& key) override;

            void LoadSettings();
            void SaveSettings();


        private:
            void OnPlaybackModeActivated(cursespp::TextLabel* label);
            void UpdatePlaybackModeLabel();
            void InitializeWindows();
            void SyncSettingsAndLayout();

            void OnLocalConnectionChanged(cursespp::Checkbox*, bool local);
            void OnTlsCheckboxChanged(cursespp::Checkbox* cb, bool checked);
            void OnActivateTranscoderFormat(cursespp::TextLabel* tl);
            void OnActivateTranscoderBitrate(cursespp::TextLabel* tl);

            musik::core::api::Context& musikcore;

            musik::core::api::Settings prefs { MC_SETTINGS_APPLICATION };
            std::shared_ptr<cursespp::TextLabel> httpPortLabel, wssPortLabel, hostLabel, pwLabel;
            std::shared_ptr<cursespp::TextInput> httpPortInput, wssPortInput, hostInput, pwInput;
            std::shared_ptr<cursespp::Checkbox> localCheckbox, tlsCheckbox, untrustedHttpCheckbox, transcoderCheckbox;
            std::shared_ptr<cursespp::TextLabel> transcoderFormatDropdown, transcoderBitrateDropdown, playbackModeDropdown;
    };
} }
