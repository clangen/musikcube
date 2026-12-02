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

#include <musikcore/settings.hpp>
#include <musikcore/playback.hpp>
#include <app/util/SettingKeys.h>
#include <cursespp/DialogOverlay.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/SimpleScrollAdapter.h>

#include "RemoteLibrarySettingsLayout.h"
#include <cursespp/Screen.h>

#include <cursespp/App.h>
#include <cursespp/Colors.h>
#include <app/overlay/SettingsOverlays.h>

#include <algorithm>
#include <vector>

using namespace musik;
using namespace musik::core;
using namespace musik::core::sdk;
using namespace musik::cube;
using namespace cursespp;

constexpr const char* kArrowSymbol = "> ";

static int getIntFromTextInput(TextInput& input, int defaultValue = -1) {
    try {
        return std::stoi(input.GetText());
    }
    catch (...) {
        return defaultValue;
    }
}

static inline int longestStringLength(const std::vector<std::string>&& keys) {
    int max = 0;
    for (auto& str: keys) {
        int len = narrow_cast<int>(u8cols(_TSTR(str)));
        max = len > max ? len : max;
    }
    return max;
}

RemoteLibrarySettingsLayout::RemoteLibrarySettingsLayout(api::Context& musikcore)
: OverlayBase()
, musikcore(musikcore) {
    this->InitializeWindows();
    this->LoadSettings();
}

bool RemoteLibrarySettingsLayout::KeyPress(const std::string& key) {
    if (key == "^[" || key == "ESC") {
        this->SaveSettings();
        this->Dismiss();
        return true;
    }
    return OverlayBase::KeyPress(key);
}

void RemoteLibrarySettingsLayout::Layout() {
    const int width = std::min(60, Screen::GetWidth());
    const int height = std::min(this->localCheckbox->IsChecked() ? 11 : 19, Screen::GetHeight());
    this->MoveAndResize((Screen::GetWidth() - width) / 2, (Screen::GetHeight() - height) / 2, width, height);
    const int labelWidth = longestStringLength({
        "settings_library_type_remote_hostname",
        "settings_library_type_remote_wss_port",
        "settings_library_type_remote_http_port",
        "settings_library_type_remote_password"
     });

    const int checkboxWidth = narrow_cast<int>(
        u8cols(_TSTR("settings_library_type_remote_use_tls")) + 4);

    int const cx = this->GetContentWidth();
    int const inputWidth = std::min((int) 32, (int) (cx - labelWidth - 1));
    int y = 1;
    this->localCheckbox->MoveAndResize(1, y++, cx - 2, 1);
    ++y;
    if (!this->localCheckbox->IsChecked()) {
        this->hostLabel->MoveAndResize(0, y, labelWidth, 1);
        this->hostInput->MoveAndResize(labelWidth + 1, y++, inputWidth, 1);
        this->wssPortLabel->MoveAndResize(0, y, labelWidth, 1);
        this->wssPortInput->MoveAndResize(labelWidth + 1, y++, 5, 1);
        this->httpPortLabel->MoveAndResize(0, y, labelWidth, 1);
        this->httpPortInput->MoveAndResize(labelWidth + 1, y++, 5, 1);
        this->pwLabel->MoveAndResize(0, y, labelWidth, 1);
        this->pwInput->MoveAndResize(labelWidth + 1, y++, inputWidth, 1);

        ++y;
        this->tlsCheckbox->MoveAndResize(1, y++, checkboxWidth, 1);
        this->untrustedHttpCheckbox->MoveAndResize(1, y++, cx - 2, 1);

        ++y;
    }
    this->transcoderCheckbox->MoveAndResize(1, y++, cx - 2, 1);
    this->transcoderFormatDropdown->MoveAndResize(5, y++, cx - 6, 1);
    this->transcoderBitrateDropdown->MoveAndResize(5, y++, cx - 6, 1);

    ++y;
    this->playbackModeDropdown->MoveAndResize(1, y, cx - 2, 1);
}

void RemoteLibrarySettingsLayout::OnPlaybackModeActivated(cursespp::TextLabel*) {
    auto options = std::make_shared<SimpleScrollAdapter>();
    options->SetSelectable(true);
    options->AddEntry(_TSTR("settings_playback_streaming"));
    options->AddEntry(_TSTR("settings_library_type_remote"));

    auto menu = std::make_shared<ListOverlay>();
    menu->SetAdapter(options)
        .SetTitle(_TSTR("settings_playback_mode"))
        .SetSelectedIndex(this->musikcore.GetPlayback().Status().destination == MC_PLAYBACK_DESTINATION_REMOTE ? 1 : 0)
        .SetItemSelectedCallback([this](ListOverlay*, IScrollAdapterPtr, size_t index) {
            const bool remote = index == 1;
            const auto destination = remote ? MC_PLAYBACK_DESTINATION_REMOTE : MC_PLAYBACK_DESTINATION_LOCAL;
            if (destination == this->musikcore.GetPlayback().Status().destination) {
                return;
            }
            this->SaveSettings();
            if (this->musikcore.ConfigurePlaybackDestination(destination) != MC_OK) {
                auto dialog = std::make_shared<DialogOverlay>();
                dialog->SetTitle(_TSTR("default_overlay_title"))
                    .SetMessage(_TSTR("settings_playback_destination_unavailable"))
                    .AddButton("KEY_ENTER", "ENTER", _TSTR("button_ok"), [](std::string) {});
                App::Overlays().Push(dialog);
                return;
            }
            this->prefs.SetBool(cube::prefs::keys::ControlPlaybackOnServer, remote);
            this->prefs.Save();
            this->UpdatePlaybackModeLabel();
        });
    App::Overlays().Push(menu);
}

void RemoteLibrarySettingsLayout::UpdatePlaybackModeLabel() {
    const bool remote = this->musikcore.GetPlayback().Status().destination == MC_PLAYBACK_DESTINATION_REMOTE;
    this->playbackModeDropdown->SetText(kArrowSymbol + _TSTR("settings_playback_mode") + ": " +
        (remote ? _TSTR("settings_library_type_remote") : _TSTR("settings_playback_streaming")));
}

void RemoteLibrarySettingsLayout::OnLocalConnectionChanged(Checkbox*, bool local) {
    // Expand and position the fields before AddWindow shows their panels.
    if (!local && this->IsVisible()) {
        this->Layout();
    }

    for (const auto& control : std::initializer_list<IWindowPtr>{
        this->hostInput, this->pwInput, this->wssPortInput, this->httpPortInput,
        this->tlsCheckbox, this->untrustedHttpCheckbox, this->hostLabel, this->pwLabel,
        this->wssPortLabel, this->httpPortLabel })
    {
        if (local) {
            this->RemoveWindow(control);
        }
        else {
            this->AddWindow(control);
        }
    }
    if (local && this->IsVisible()) {
        this->Layout();
    }
}

void RemoteLibrarySettingsLayout::OnTlsCheckboxChanged(cursespp::Checkbox* cb, bool checked) {
    if (checked) {
        SettingsOverlays::CheckShowTlsWarningDialog();
    }
}

void RemoteLibrarySettingsLayout::InitializeWindows() {
    this->SetFrameTitle(_TSTR("settings_remote_connection_title"));

    this->hostLabel = std::make_shared<TextLabel>();
    this->hostLabel->SetText(_TSTR("settings_library_type_remote_hostname"), text::AlignRight);
    this->hostInput = std::make_shared<TextInput>(TextInput::StyleLine);

    this->wssPortLabel = std::make_shared<TextLabel>();
    this->wssPortLabel->SetText(_TSTR("settings_library_type_remote_wss_port"), text::AlignRight);
    this->wssPortInput = std::make_shared<TextInput>(TextInput::StyleLine);

    this->tlsCheckbox = std::make_shared<Checkbox>();
    this->tlsCheckbox->SetText(_TSTR("settings_library_type_remote_use_tls"));

    this->httpPortLabel = std::make_shared<TextLabel>();
    this->httpPortLabel->SetText(_TSTR("settings_library_type_remote_http_port"), text::AlignRight);
    this->httpPortInput = std::make_shared<TextInput>(TextInput::StyleLine);

    this->tlsCheckbox->CheckChanged.connect(this, &RemoteLibrarySettingsLayout::OnTlsCheckboxChanged);
    this->untrustedHttpCheckbox = std::make_shared<Checkbox>();
    this->untrustedHttpCheckbox->SetText(_TSTR("settings_library_type_remote_allow_untrusted_https"));

    this->pwLabel = std::make_shared<TextLabel>();
    this->pwLabel->SetText(_TSTR("settings_library_type_remote_password"), text::AlignRight);
    this->pwInput = std::make_shared<TextInput>(TextInput::StyleLine);
    this->pwInput->SetInputMode(IInput::InputPassword);

    this->transcoderCheckbox = std::make_shared<Checkbox>();
    this->transcoderCheckbox->SetText(_TSTR("settings_library_type_remote_library_transcoder_enable"));
    this->transcoderFormatDropdown = std::make_shared<TextLabel>();
    this->transcoderFormatDropdown->Activated.connect(this, &RemoteLibrarySettingsLayout::OnActivateTranscoderFormat);
    this->transcoderBitrateDropdown = std::make_shared<TextLabel>();
    this->transcoderBitrateDropdown->Activated.connect(this, &RemoteLibrarySettingsLayout::OnActivateTranscoderBitrate);

    this->playbackModeDropdown = std::make_shared<TextLabel>();
    this->playbackModeDropdown->Activated.connect(this, &RemoteLibrarySettingsLayout::OnPlaybackModeActivated);
    this->localCheckbox = std::make_shared<Checkbox>();
    this->localCheckbox->SetText(_TSTR("settings_remote_connect_local"));
    this->localCheckbox->CheckChanged.connect(this, &RemoteLibrarySettingsLayout::OnLocalConnectionChanged);

    int order = 0;
    this->localCheckbox->SetFocusOrder(order++);
    this->hostInput->SetFocusOrder(order++);
    this->wssPortInput->SetFocusOrder(order++);
    this->httpPortInput->SetFocusOrder(order++);
    this->pwInput->SetFocusOrder(order++);
    this->tlsCheckbox->SetFocusOrder(order++);
    this->untrustedHttpCheckbox->SetFocusOrder(order++);
    this->transcoderCheckbox->SetFocusOrder(order++);
    this->transcoderFormatDropdown->SetFocusOrder(order++);
    this->transcoderBitrateDropdown->SetFocusOrder(order++);
    this->playbackModeDropdown->SetFocusOrder(order++);

    style(*this->localCheckbox);
    this->AddWindow(this->localCheckbox);

    style(*this->hostLabel);
    this->AddWindow(this->hostLabel);
    style(*this->hostInput);
    this->AddWindow(this->hostInput);
    style(*this->pwLabel);
    this->AddWindow(this->pwLabel);
    style(*this->pwInput);
    this->AddWindow(this->pwInput);
    style(*this->wssPortLabel);
    this->AddWindow(this->wssPortLabel);
    style(*this->wssPortInput);
    this->AddWindow(this->wssPortInput);
    style(*this->httpPortLabel);
    this->AddWindow(this->httpPortLabel);
    style(*this->httpPortInput);
    this->AddWindow(this->httpPortInput);
    style(*this->tlsCheckbox);
    this->AddWindow(this->tlsCheckbox);
    style(*this->untrustedHttpCheckbox);
    this->AddWindow(this->untrustedHttpCheckbox);
    style(*this->transcoderCheckbox);
    this->AddWindow(this->transcoderCheckbox);
    style(*this->transcoderFormatDropdown);
    this->AddWindow(this->transcoderFormatDropdown);
    style(*this->transcoderBitrateDropdown);
    this->AddWindow(this->transcoderBitrateDropdown);
    style(*this->playbackModeDropdown);
    this->AddWindow(this->playbackModeDropdown);
}

void RemoteLibrarySettingsLayout::LoadSettings() {
    this->UpdatePlaybackModeLabel();

    auto host = prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_HOSTNAME, "127.0.0.1");
    auto const wssPort = prefs.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT, MC_REMOTE_DEFAULT_WEBSOCKET_PORT);
    auto const httpPort = prefs.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_PORT, MC_REMOTE_DEFAULT_HTTP_PORT);
    auto const password = prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_PASSWORD, "");
    auto const wssTls = prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_TLS, false);
    auto const httpTls = prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS, false);
    const bool local = prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, false);
    this->localCheckbox->SetChecked(local);
    this->OnLocalConnectionChanged(this->localCheckbox.get(), local);
    this->hostInput->SetText(host);
    this->wssPortInput->SetText(std::to_string(wssPort));
    this->tlsCheckbox->SetChecked(wssTls || httpTls);
    this->httpPortInput->SetText(std::to_string(httpPort));
    this->untrustedHttpCheckbox->SetChecked(
        prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS_ALLOW_UNTRUSTED_CERTIFICATE, false));
    this->pwInput->SetText(password);

    this->transcoderCheckbox->SetChecked(prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_ENABLED, false));

    const std::string transcodeFormat = prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_FORMAT, "ogg");
    this->transcoderFormatDropdown->SetText(
        kArrowSymbol +
        u8fmt(_TSTR(
            "settings_library_type_remote_library_transcoder_format"),
            transcodeFormat.c_str()));

    const int transcodeBitrate = prefs.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_BITRATE, 192);
    this->transcoderBitrateDropdown->SetText(
        kArrowSymbol +
        u8fmt(_TSTR(
            "settings_library_type_remote_library_transcoder_bitrate"),
            transcodeBitrate));

}

void RemoteLibrarySettingsLayout::SyncSettingsAndLayout() {
    this->SaveSettings();
    this->LoadSettings();
    this->Layout();
}

void RemoteLibrarySettingsLayout::SaveSettings() {
    auto host = this->hostInput->GetText();
    auto wssPort = getIntFromTextInput(*this->wssPortInput, MC_REMOTE_DEFAULT_WEBSOCKET_PORT);
    auto httpPort = getIntFromTextInput(*this->httpPortInput, MC_REMOTE_DEFAULT_HTTP_PORT);
    auto password = this->pwInput->GetText();
    auto const useTls = this->tlsCheckbox->IsChecked();
    auto const allowUntrustedHttp = this->untrustedHttpCheckbox->IsChecked();
    auto const transcoderEnabled = this->transcoderCheckbox->IsChecked();

    if (host.empty()) {
        host = "127.0.0.1";
    }
    if (wssPort > UINT16_MAX || wssPort <= 0) {
        wssPort = MC_REMOTE_DEFAULT_WEBSOCKET_PORT;
    }
    if (httpPort > UINT16_MAX || httpPort <= 0) {
        httpPort = MC_REMOTE_DEFAULT_HTTP_PORT;
    }

    /* Replacing an unchanged connection would invalidate queued track origins. */
    const bool local = this->localCheckbox->IsChecked();
    const bool changed = local != prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, false) ||
        host != prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_HOSTNAME, "127.0.0.1") ||
        wssPort != prefs.GetInt(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT, MC_REMOTE_DEFAULT_WEBSOCKET_PORT) ||
        password != prefs.GetString(MC_SETTING_KEY_REMOTE_LIBRARY_PASSWORD) ||
        useTls != prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_TLS);

    prefs.Write({
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL, local),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_HOSTNAME, host),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_PORT, wssPort),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_PORT, httpPort),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_PASSWORD, password),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_WSS_TLS, useTls),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS, useTls),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_HTTP_TLS_ALLOW_UNTRUSTED_CERTIFICATE, allowUntrustedHttp),
        api::Setting(MC_SETTING_KEY_REMOTE_LIBRARY_TRANSCODER_ENABLED, transcoderEnabled)
    });

    const auto status = this->musikcore.GetLibraryStatus();
    const bool retry = status.kind == MC_LIBRARY_REMOTE &&
        (status.state == MC_LIBRARY_DISCONNECTED || status.state == MC_LIBRARY_AUTHENTICATION_FAILED);
    if (changed || retry) {
        this->musikcore.ReconnectRemoteLibrary();
    }
}

void RemoteLibrarySettingsLayout::OnActivateTranscoderFormat(cursespp::TextLabel* tl) {
    SettingsOverlays::ShowTranscoderFormatOverlay([this]() {
        this->SyncSettingsAndLayout();
    });
}

void RemoteLibrarySettingsLayout::OnActivateTranscoderBitrate(cursespp::TextLabel* tl) {
    SettingsOverlays::ShowTranscoderBitrateOverlay([this]() {
        this->SyncSettingsAndLayout();
    });
}
