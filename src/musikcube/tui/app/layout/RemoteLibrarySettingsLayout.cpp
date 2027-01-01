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
#include "RemoteLibrarySettingsLayout.h"

#include <app/overlay/SettingsOverlays.h>
#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <algorithm>
#include <charconv>

using namespace musik::core::sdk;
using namespace musik::cube;
using namespace cursespp;

namespace {
    const std::vector<std::string> formats { "mp3", "opus", "ogg", "flac", "aac" };
    constexpr auto arrow = "> ";

    int readPort(const std::string& text) {
        int port = 0;
        const auto end = text.data() + text.size();
        const auto result = std::from_chars(text.data(), end, port);
        return result.ec == std::errc() && result.ptr == end ? port : 0;
    }

    std::string playbackMode(bool control) {
        return arrow + _TSTR("settings_playback_mode") + ": " +
            _TSTR(control ? "settings_library_type_remote" : "settings_playback_streaming");
    }

    void showServerOptions(const std::string& title, const std::vector<std::string>& labels, size_t selected,
        std::function<void(size_t)> choose) {
        auto adapter = std::make_shared<SimpleScrollAdapter>();
        adapter->SetSelectable(true);
        adapter->SetMaxEntries(labels.size());
        auto columns = u8cols(title);
        for (const auto& label : labels) {
            adapter->AddEntry(label);
            columns = std::max(columns, u8cols(label));
        }

        /* allow for the frame, padding and a scrollbar on short terminals. */
        auto menu = std::make_shared<ListOverlay>();
        menu->SetAdapter(adapter)
            .SetTitle(title)
            .SetWidth(std::max(26, bounded_int(columns) + 6))
            .SetSelectedIndex(selected)
            .SetItemSelectedCallback([choose = std::move(choose)](ListOverlay*, IScrollAdapterPtr rows, size_t index) {
                if (index < rows->GetEntryCount()) {
                    choose(index);
                }
            });
        App::Overlays().Push(menu);
    }
}

RemoteLibrarySettingsLayout::RemoteLibrarySettingsLayout() {
    this->SetFrameVisible(false);
    this->SetContentColor(Color::OverlayContent);

    int order = 0;
    const auto add = [this, &order](const auto& window) {
        window->SetContentColor(Color::OverlayContent);
        window->SetFocusedContentColor(Color::OverlayTextFocused);
        window->SetFocusOrder(order++);
        this->AddWindow(window);
    };
    const auto field = [this, &add](auto& label, auto& input, const char* key) {
        label = std::make_shared<TextLabel>(_TSTR(key), text::AlignRight);
        label->SetContentColor(Color::OverlayContent);
        label->Activated.connect(this, &RemoteLibrarySettingsLayout::OnLabelActivated);
        this->AddWindow(label);
        input = std::make_shared<TextInput>(TextInput::StyleLine);
        input->SetEnterEnabled(false);
        input->TextChanged.connect(this, &RemoteLibrarySettingsLayout::OnTextChanged);
        add(input);
    };
    field(this->nameLabel, this->nameInput, "settings_library_name");
    field(this->hostLabel, this->hostInput, "settings_library_type_remote_hostname");
    field(this->wssPortLabel, this->wssPortInput, "settings_library_type_remote_wss_port");
    field(this->httpPortLabel, this->httpPortInput, "settings_library_type_remote_http_port");
    field(this->pwLabel, this->pwInput, "settings_library_type_remote_password");
    this->pwInput->SetInputMode(IInput::InputPassword);

    const auto checkbox = [this, &add](const char* label) {
        auto control = std::make_shared<Checkbox>();
        control->SetText(_TSTR(label));
        control->CheckChanged.connect(this, &RemoteLibrarySettingsLayout::OnCheckboxChanged);
        add(control);
        return control;
    };
    this->tlsCheckbox = checkbox("settings_library_type_remote_use_tls");
    this->untrustedHttpCheckbox = checkbox("settings_library_type_remote_allow_untrusted_https");
    this->playbackModeDropdown = std::make_shared<TextLabel>();
    this->playbackModeDropdown->Activated.connect(this, &RemoteLibrarySettingsLayout::OnPlaybackModeActivated);
    add(this->playbackModeDropdown);
    this->transcoderCheckbox = checkbox("settings_library_type_remote_library_transcoder_enable");
    this->transcoderFormatDropdown = std::make_shared<TextLabel>();
    this->transcoderFormatDropdown->Activated.connect(this, &RemoteLibrarySettingsLayout::OnActivateTranscoderFormat);
    add(this->transcoderFormatDropdown);
    this->transcoderBitrateDropdown = std::make_shared<TextLabel>();
    this->transcoderBitrateDropdown->Activated.connect(this, &RemoteLibrarySettingsLayout::OnActivateTranscoderBitrate);
    add(this->transcoderBitrateDropdown);
    this->Load({});
}

void RemoteLibrarySettingsLayout::Load(const SavedRemoteLibrary& remote) {
    this->id = remote.id;
    /* the local server's endpoint and credentials come from its plugin. */
    if (this->connectLocal != remote.connectLocal) {
        this->connectLocal = remote.connectLocal;
        const IWindowPtr endpoint[] {
            this->hostInput, this->wssPortInput, this->httpPortInput, this->pwInput,
            this->hostLabel, this->wssPortLabel, this->httpPortLabel, this->pwLabel,
            this->tlsCheckbox, this->untrustedHttpCheckbox,
        };
        for (const auto& control : endpoint) {
            if (this->connectLocal) {
                control->Hide();
            }
            else {
                control->Show();
            }
        }
        this->IndexFocusables();
    }
    this->savedPassword = remote.password;
    this->onlyUnrecognized = remote.transcodeMode == MC_REMOTE_TRANSCODE_UNRECOGNIZED;
    this->nameInput->SetText(remote.name);
    this->hostInput->SetText(remote.host);
    this->wssPortInput->SetText(std::to_string(remote.websocketPort));
    this->httpPortInput->SetText(std::to_string(remote.httpPort));
    this->pwInput->SetText(remote.password);
    this->tlsCheckbox->SetChecked(remote.tls);
    this->untrustedHttpCheckbox->SetChecked(remote.allowUntrusted);
    this->transcoderCheckbox->SetChecked(remote.transcodeMode);
    this->controlPlayback = remote.controlPlayback;
    this->format = formats.at(remote.encoder);
    this->bitrate = remote.bitrate;
    this->UpdateChoices();
}

SavedRemoteLibrary RemoteLibrarySettingsLayout::Remote() const {
    return {
        .id = this->id,
        .name = this->nameInput->GetText(),
        .host = this->hostInput->GetText(),
        .password = this->pwInput->GetText(),
        .websocketPort = readPort(this->wssPortInput->GetText()),
        .httpPort = readPort(this->httpPortInput->GetText()),
        .tls = this->tlsCheckbox->IsChecked(),
        .allowUntrusted = this->untrustedHttpCheckbox->IsChecked(),
        .transcodeMode = !this->transcoderCheckbox->IsChecked()
            ? MC_REMOTE_TRANSCODE_ORIGINAL
            : (this->onlyUnrecognized ? MC_REMOTE_TRANSCODE_UNRECOGNIZED : MC_REMOTE_TRANSCODE_ALWAYS),
        .encoder = static_cast<mc_remote_transcoder_format>(std::ranges::find(formats, this->format) - formats.begin()),
        .bitrate = static_cast<uint32_t>(this->bitrate),
        .controlPlayback = this->controlPlayback,
        .connectLocal = this->connectLocal,
    };
}

int RemoteLibrarySettingsLayout::LabelWidth() const {
    return bounded_int(std::max({ this->nameLabel->Length(), this->hostLabel->Length(), this->wssPortLabel->Length(),
        this->httpPortLabel->Length(), this->pwLabel->Length() }));
}

int RemoteLibrarySettingsLayout::MinimumWidth() const {
    const auto options = std::max({ this->tlsCheckbox->Length(), this->untrustedHttpCheckbox->Length(),
        this->transcoderCheckbox->Length(), u8cols(playbackMode(false)), u8cols(playbackMode(true)),
        u8cols(u8fmt(_TSTR("settings_library_type_remote_library_transcoder_format"), "opus")) + 6,
        u8cols(u8fmt(_TSTR("settings_library_type_remote_library_transcoder_bitrate"), 320)) + 6 });
    return std::max(this->LabelWidth() + 17, bounded_int(options));
}

void RemoteLibrarySettingsLayout::OnLayout() {
    const int width = this->GetContentWidth();
    const int labelWidth = this->LabelWidth();
    const int inputWidth = width - labelWidth - 1;
    int y = 0;
    const auto field = [&](const auto& label, const auto& input, int cells) {
        label->MoveAndResize(0, y, labelWidth, 1);
        input->MoveAndResize(labelWidth + 1, y++, cells, 1);
    };
    field(this->nameLabel, this->nameInput, inputWidth);
    if (!this->connectLocal) {
        field(this->hostLabel, this->hostInput, inputWidth);
        field(this->wssPortLabel, this->wssPortInput, 6);
        field(this->httpPortLabel, this->httpPortInput, 6);
        field(this->pwLabel, this->pwInput, inputWidth);
        ++y;
        this->tlsCheckbox->MoveAndResize(0, y++, width, 1);
        this->untrustedHttpCheckbox->MoveAndResize(0, y++, width, 1);
    }
    ++y;
    this->playbackModeDropdown->MoveAndResize(0, y++, width, 1);
    this->transcoderCheckbox->MoveAndResize(0, y++, width, 1);
    this->transcoderFormatDropdown->MoveAndResize(4, y++, width - 4, 1);
    this->transcoderBitrateDropdown->MoveAndResize(4, y, width - 4, 1);
}

void RemoteLibrarySettingsLayout::UpdateChoices() {
    this->playbackModeDropdown->SetText(playbackMode(this->controlPlayback));
    this->transcoderFormatDropdown->SetText(
        arrow + u8fmt(_TSTR("settings_library_type_remote_library_transcoder_format"), this->format.c_str()));
    this->transcoderBitrateDropdown->SetText(
        arrow + u8fmt(_TSTR("settings_library_type_remote_library_transcoder_bitrate"), this->bitrate));
}

void RemoteLibrarySettingsLayout::OnPlaybackModeActivated(TextLabel*) {
    showServerOptions(_TSTR("settings_playback_mode"),
        { _TSTR("settings_playback_streaming"), _TSTR("settings_library_type_remote") }, this->controlPlayback ? 1 : 0,
        [this](size_t index) {
            this->controlPlayback = index == 1;
            this->UpdateChoices();
        });
}

void RemoteLibrarySettingsLayout::OnLabelActivated(TextLabel* label) {
    for (const auto& input :
        { this->nameInput, this->hostInput, this->wssPortInput, this->httpPortInput, this->pwInput })
    {
        if (input->GetY() == label->GetY()) {
            this->SetFocus(input);
            return;
        }
    }
}

void RemoteLibrarySettingsLayout::OnTextChanged(TextInput* input, std::string) {
    /* loading a preview also changes the inputs. only typing affects the unsaved indicator. */
    if (input->IsFocused()) {
        if (input == this->hostInput.get() || input == this->wssPortInput.get() || input == this->httpPortInput.get()) {
            this->EndpointChanged();
        }
        this->GetParent()->Redraw();
    }
}

void RemoteLibrarySettingsLayout::EndpointChanged() {
    this->untrustedHttpCheckbox->SetChecked(false);
    if (!this->savedPassword.empty() && this->pwInput->GetText() == this->savedPassword) {
        this->pwInput->SetText("");
    }
}

void RemoteLibrarySettingsLayout::OnCheckboxChanged(Checkbox* checkbox, bool checked) {
    if (checkbox == this->tlsCheckbox.get() && checkbox->IsFocused()) {
        this->EndpointChanged();
    }
    this->GetParent()->Redraw();
    if (checkbox == this->tlsCheckbox.get() && checked) {
        SettingsOverlays::CheckShowTlsWarningDialog();
    }
}

void RemoteLibrarySettingsLayout::OnActivateTranscoderFormat(TextLabel*) {
    const auto current = std::find(formats.begin(), formats.end(), this->format);
    showServerOptions(_TSTR("settings_library_type_remote_library_transcoder_format_overlay_title"), formats,
        current == formats.end() ? 0 : current - formats.begin(), [this](size_t index) {
            this->format = formats[index];
            this->UpdateChoices();
        });
}

void RemoteLibrarySettingsLayout::OnActivateTranscoderBitrate(TextLabel*) {
    static const std::vector<int> bitrates { 64, 96, 128, 192, 256, 320 };
    std::vector<std::string> labels;
    size_t selected = 0;
    for (const auto bitrate : bitrates) {
        if (bitrate == this->bitrate) {
            selected = labels.size();
        }
        labels.push_back(std::to_string(bitrate));
    }
    showServerOptions(_TSTR("settings_library_type_remote_library_transcoder_bitrate_overlay_title"), labels, selected,
        [this](size_t index) {
            this->bitrate = bitrates[index];
            this->UpdateChoices();
        });
}
