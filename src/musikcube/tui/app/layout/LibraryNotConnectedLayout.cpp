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
#include <app/layout/LibraryNotConnectedLayout.h>
#include <app/util/Locale.h>
#include <cursespp/Colors.h>
#include <app/util/Hotkeys.h>
#include <app/util/Messages.h>
#include <algorithm>
#include <map>

using namespace musik::cube;
using namespace musik::core;
using namespace cursespp;

namespace {
    constexpr auto editKey = "e";
}

static inline std::string resolveErrorMessage(const api::LibraryStatus& library) {
    static const std::map<mc_library_connection_error, std::string> kStateToErrorString = {
        { MC_LIBRARY_CONNECTION_CLOSED, "library_error_closed_by_server" },
        { MC_LIBRARY_CONNECTION_FAILED, "library_error_connection_failed" },
        { MC_LIBRARY_CONNECTION_INVALID_PASSWORD, "library_error_invalid_password" },
        { MC_LIBRARY_CONNECTION_INCOMPATIBLE_VERSION, "library_error_incompatible_version" },
    };

    if (library.kind == MC_LIBRARY_REMOTE) {
        const auto error = library.error;
        const auto it = kStateToErrorString.find(error);
        if (it != kStateToErrorString.end()) {
            std::string value = _TSTR(it->second);
            if (error == MC_LIBRARY_CONNECTION_INCOMPATIBLE_VERSION) {
                value += " (" + library.serverVersion + ")";
            }
            return value;
        }
        return _TSTR("library_error_connection_failed");
    }

    if (library.state == MC_LIBRARY_AUTHENTICATION_FAILED) {
        return _TSTR("library_error_invalid_password");
    }

    return _TSTR("library_error_unknown");
}

static inline std::string resolveMessageText(const api::LibraryStatus& library) {
    auto host = library.endpoint;
    if (host.find("ws://") == 0) {
        host = host.substr(5);
    }
    if (!host.empty()) {
        return u8fmt(_TSTR("library_not_connected_with_hostname"), host.c_str());
    }
    return _TSTR("library_not_connected");
}

LibraryNotConnectedLayout::LibraryNotConnectedLayout(
    api::Context& musikcore, const LibraryConnections& connections)
: musikcore(musikcore)
, connections(connections)
{
    this->messageText = std::make_shared<TextLabel>("", text::AlignCenter);
    this->messageText->SetContentColor(Color::TextError);
    this->errorText = std::make_shared<TextLabel>("", text::AlignCenter);
    this->errorText->SetContentColor(Color::TextDisabled);
    this->actions = std::make_shared<ShortcutsWindow>();
    this->actions->SetContentColor(Color::ContentColorDefault);
    this->actions->SetChangedCallback([this](const std::string& key) {
        this->KeyPress(key);
    });
    this->AddWindow(this->messageText);
    this->AddWindow(this->errorText);
    this->AddWindow(this->actions);
    this->UpdateErrorText();
}

void LibraryNotConnectedLayout::OnLayout() {
    LayoutBase::OnLayout();
    const int cx = this->GetContentWidth();
    const int cy = this->GetContentHeight();
    this->messageText->MoveAndResize(1, (cy / 2) - 2, cx - 2, 1);
    this->errorText->MoveAndResize(1, (cy / 2) - 1, cx - 2, 1);
    this->actions->MoveAndResize(1, (cy / 2) + 1, cx - 2, 1);
}

void LibraryNotConnectedLayout::OnVisibilityChanged(bool visible) {
    LayoutBase::OnVisibilityChanged(visible);
    if (visible) {
        this->UpdateErrorText();
    }
}

bool LibraryNotConnectedLayout::KeyPress(const std::string& key) {
    const auto id = this->connections.Active();
    if (id != DefaultLocalLibrary && !this->connections.Connecting()) {
        if (Hotkeys::Is(Hotkeys::ViewRefresh, key)) {
            this->Broadcast(message::SelectLibrary, id);
            return true;
        }
        if (key == editKey) {
            const auto configure = this->connections.IsLocal(id)
                ? message::ConfigureLocalLibrary
                : message::ConfigureRemoteLibraries;
            this->Broadcast(configure, id);
            return true;
        }
    }
    return LayoutBase::KeyPress(key);
}

void LibraryNotConnectedLayout::UpdateErrorText() {
    this->actions->RemoveAll();
    if (this->connections.Active() != DefaultLocalLibrary) {
        if (const auto* local = this->connections.FindLocal(this->connections.Active())) {
            this->messageText->SetText(u8fmt(_TSTR("settings_local_open_failed"), local->name.c_str()));
            this->errorText->SetText("");
            this->actions->AddShortcut(Hotkeys::Get(Hotkeys::ViewRefresh), _TSTR("button_retry"));
            this->actions->AddShortcut(editKey, _TSTR("settings_configure_local_libraries"));
            return;
        }
        const auto& remotes = this->connections.Remotes();
        const auto selected = std::ranges::find(remotes, this->connections.Active(), &SavedRemoteLibrary::id);
        const auto error = this->connections.Error();
        const bool connecting = this->connections.Connecting();
        this->messageText->SetText(connecting
            ? _TSTR("library_connecting")
            : u8fmt(_TSTR("library_not_connected_with_hostname"), selected->Title().c_str()));
        this->errorText->SetText(error.empty() && !connecting ? _TSTR("library_offline") : error);
        if (!connecting) {
            this->actions->AddShortcut(Hotkeys::Get(Hotkeys::ViewRefresh), _TSTR("button_retry"));
            this->actions->AddShortcut(editKey, _TSTR("library_edit_connection"));
        }
        return;
    }

    this->actions->SetStatus(_TSTR("library_configuration_in_settings"), Color::ContentColorDefault);
    const auto status = this->musikcore.GetLibraryStatus();
    auto format = status.state == MC_LIBRARY_CONNECTING
        ? _TSTR("library_error_format_retrying") : _TSTR("library_error_format");
    auto error = u8fmt(format, resolveErrorMessage(status).c_str());
    this->errorText->SetText(error);
    this->messageText->SetText(resolveMessageText(status));
}

void LibraryNotConnectedLayout::SetShortcutsWindow(cursespp::ShortcutsWindow* shortcuts) {
    if (shortcuts) {
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateConsole), _TSTR("shortcuts_console"));
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateSettings), _TSTR("shortcuts_settings"));
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateLibrary), _TSTR("shortcuts_library"));

        shortcuts->SetActive(Hotkeys::Get(Hotkeys::NavigateLibrary));
    }
}
