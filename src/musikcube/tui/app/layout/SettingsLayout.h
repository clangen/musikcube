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

#include <cursespp/App.h>
#include <cursespp/Checkbox.h>
#include <cursespp/LayoutBase.h>
#include <cursespp/ShortcutsWindow.h>
#include <cursespp/TextLabel.h>
#include <cursespp/ITopLevelLayout.h>

#include <musikcore/context.hpp>
#include <musikcore/settings.hpp>

#include <app/util/UpdateCheck.h>

#include <sigslot/sigslot.h>
#include <vector>

namespace musik { namespace cube {
    class SettingsLayout : public cursespp::ITopLevelLayout, public cursespp::LayoutBase, public sigslot::has_slots<> {
    public:
        DELETE_COPY_AND_ASSIGNMENT_DEFAULTS(SettingsLayout)

        SettingsLayout(cursespp::App& app, musik::core::api::Context& musikcore);

        virtual ~SettingsLayout();

        /* IWindow */
        void OnVisibilityChanged(bool visible) override;
        void OnAddedToParent(IWindow* parent) override;
        void OnRemovedFromParent(IWindow* parent) override;
        void OnLayout() override;
        cursespp::IWindowPtr FocusNext() override;
        cursespp::IWindowPtr FocusPrev() override;
        bool SetFocus(cursespp::IWindowPtr window) override;

        /* ITopLevelLayout */
        void SetShortcutsWindow(cursespp::ShortcutsWindow* w) override;

    private:
        using Text = std::shared_ptr<cursespp::TextLabel>;
        using Check = std::shared_ptr<cursespp::Checkbox>;

        void InitializeWindows();
        void LoadSettings();
        void Arrange(const cursespp::IWindowPtr& target);
        cursespp::IWindowPtr MoveFocus(int direction);

        void OnCheckboxChanged(cursespp::Checkbox* checkbox, bool checked);

        void OnConfigureRemoteLibraries(cursespp::TextLabel* label);
        void OnConfigureLocalLibrary(cursespp::TextLabel* label);
        void OnOutputDriverDropdownActivated(cursespp::TextLabel* label);
        void OnOutputDeviceDropdownActivated(cursespp::TextLabel* label);
        void OnReplayGainDropdownActivated(cursespp::TextLabel* label);
        void OnTransportDropdownActivate(cursespp::TextLabel* label);
        void OnPluginsDropdownActivate(cursespp::TextLabel* label);
        void OnHotkeyDropdownActivate(cursespp::TextLabel* label);
        void OnThemeDropdownActivate(cursespp::TextLabel* label);
        void OnLocaleDropdownActivate(cursespp::TextLabel* label);
        void OnServerDropdownActivate(cursespp::TextLabel* label);
        void OnUpdateDropdownActivate(cursespp::TextLabel* label);
        void OnLastFmDropdownActivate(cursespp::TextLabel* label);
        void OnAdvancedSettingsActivate(cursespp::TextLabel* label);

        cursespp::App& app;
        musik::core::api::Context& musikcore;
        musik::core::api::Settings prefs { MC_SETTINGS_APPLICATION };

        std::vector<Text> leftColumn;
        std::vector<Text> rightColumn;
        int firstRow { 0 };
        Text serverDropdown;
        Text localeDropdown;
        Text outputDriverDropdown;
        Text outputDeviceDropdown;
        Text transportDropdown;
        Text themeDropdown;
        Text appVersion;
        Text scrollUp;
        Text scrollDown;

        Check paletteCheckbox;
        Check enableTransparencyCheckbox;
        Check saveSessionCheckbox;

        UpdateCheck updateCheck;
    };
} }
