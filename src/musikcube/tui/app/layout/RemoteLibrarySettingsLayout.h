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

#include <cursespp/LayoutBase.h>
#include <cursespp/TextLabel.h>
#include <cursespp/TextInput.h>
#include <cursespp/Checkbox.h>
#include <app/util/LibraryConnections.h>

namespace musik { namespace cube {
    class RemoteLibrarySettingsLayout : public cursespp::LayoutBase, public sigslot::has_slots<> {
    public:
        DELETE_COPY_AND_ASSIGNMENT_DEFAULTS(RemoteLibrarySettingsLayout)

        RemoteLibrarySettingsLayout();

        void Load(const SavedRemoteLibrary& remote);
        SavedRemoteLibrary Remote() const;
        int MinimumWidth() const;
        void OnLayout() override;

    private:
        int LabelWidth() const;
        void OnLabelActivated(cursespp::TextLabel* label);
        void OnTextChanged(cursespp::TextInput* input, std::string text);
        void OnPlaybackModeActivated(cursespp::TextLabel* label);
        void EndpointChanged();
        void OnCheckboxChanged(cursespp::Checkbox* cb, bool checked);
        void OnActivateTranscoderFormat(cursespp::TextLabel* label);
        void OnActivateTranscoderBitrate(cursespp::TextLabel* label);
        void UpdateChoices();

        LibraryId id = DefaultLocalLibrary;
        bool connectLocal = false;
        bool onlyUnrecognized = false;
        std::string savedPassword;
        bool controlPlayback = false;
        std::string format;
        int bitrate = 0;
        std::shared_ptr<cursespp::TextLabel> nameLabel, httpPortLabel, wssPortLabel, hostLabel, pwLabel;
        std::shared_ptr<cursespp::TextInput> nameInput, httpPortInput, wssPortInput, hostInput, pwInput;
        std::shared_ptr<cursespp::Checkbox> tlsCheckbox, untrustedHttpCheckbox, transcoderCheckbox;
        std::shared_ptr<cursespp::TextLabel> transcoderFormatDropdown, transcoderBitrateDropdown, playbackModeDropdown;
    };
} }
