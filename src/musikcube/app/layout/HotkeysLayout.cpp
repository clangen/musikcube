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

#include <musikcore/common/Filesystem.h>
#include <stdafx.h>
#include <musikcore/paths.hpp>

#include <filesystem>
#include "HotkeysLayout.h"
#include <musikcore/common/String.h>
#include <cursespp/App.h>
#include <cursespp/Colors.h>
#include <cursespp/DialogOverlay.h>
#include <cursespp/Text.h>
#include <app/util/Hotkeys.h>
#include <algorithm>
#include <app/model/HotkeysAdapter.h>
#include <app/overlay/ReassignHotkeyOverlay.h>
#include <app/util/Messages.h>
#include <ctime>
#include <time.h>

using namespace cursespp;
using namespace musik::cube;
using namespace musik::core;
using namespace musik::core::sdk;

using Entry = IScrollAdapter::EntryPtr;
using Callback = std::function<void()>;

static std::string formattedTime() {
    char buffer[128] = { 0 };
    time_t rawtime;
    time(&rawtime);
    struct tm timeinfo {};
#ifdef _WIN32
    if (localtime_s(&timeinfo, &rawtime) != 0) {
        return {};
    }
#else
    if (!localtime_r(&rawtime, &timeinfo)) {
        return {};
    }
#endif
    strftime(buffer, sizeof(buffer), "%F-%H-%M-%S", &timeinfo);
    return std::string(buffer);
}

static void confirmResetHotkeys(Callback cb) {
    auto dialog = std::make_shared<DialogOverlay>();

    (*dialog)
        .SetTitle(_TSTR("hotkeys_reset_all_title"))
        .SetMessage(_TSTR("hotkeys_reset_all_message"))
        .AddButton("^[", "ESC", _TSTR("button_no"))
        .AddButton(
            "KEY_ENTER",
            "ENTER",
            _TSTR("button_yes"),
            [cb](const std::string& str) {
                Hotkeys::Reset();
                if (cb) { cb(); }
            });

    App::Overlays().Push(dialog);
}

static void checkConflictAndSave(Hotkeys::Id id, const std::string& key, Callback cb) {
    const std::string existing = Hotkeys::Existing(key);

    if (existing == Hotkeys::Name(id)) {
        return;
    }

    if (existing.size()) {
        auto dialog = std::make_shared<DialogOverlay>();

        std::string message = _TSTR("hotkeys_conflict_message");
        str::ReplaceAll(message, "{{hotkey}}", cursespp::key::Label(key).c_str());
        str::ReplaceAll(message, "{{existing}}", existing.c_str());

        (*dialog)
            .SetTitle(_TSTR("hotkeys_conflict_title"))
            .SetMessage(message)
            .AddButton("^[", "ESC", _TSTR("button_no"))
            .AddButton(
                "KEY_ENTER",
                "ENTER",
                _TSTR("button_yes"),
                [id, key, cb](const std::string& str) {
                    Hotkeys::Set(id, key);
                    if (cb) { cb(); }
                });

        App::Overlays().Push(dialog);
    }
    else {
        Hotkeys::Set(id, key);
        if (cb) { cb(); }
    }
}

static void backupAndShowDialog() {
    const auto dir = musik::core::api::ReadPath(MC_PATH_DATA);
    std::string in = dir + "apps/hotkeys.json";
    std::string out = dir + "hotkeys-" + formattedTime() + ".json";

    std::error_code error;
    if (!dir.empty() && std::filesystem::copy_file(musik::core::sdk::fs::pathFromUtf8(in),
        musik::core::sdk::fs::pathFromUtf8(out), std::filesystem::copy_options::overwrite_existing, error))
    {
        auto dialog = std::make_shared<DialogOverlay>();

        std::string message = _TSTR("hotkeys_backup_success_message");
        str::ReplaceAll(message, "{{path}}", out.c_str());

        (*dialog)
            .SetTitle(_TSTR("hotkeys_backup_success_title"))
            .SetMessage(message)
            .AddButton("KEY_ENTER", "ENTER", _TSTR("button_ok"));

        App::Overlays().Push(dialog);
    }
    else {
        auto dialog = std::make_shared<DialogOverlay>();

        std::string message = _TSTR("hotkeys_backup_failure_message");
        str::ReplaceAll(message, "{{path}}", dir.c_str());

        (*dialog)
            .SetTitle(_TSTR("hotkeys_backup_failure_title"))
            .SetMessage(message)
            .AddButton("KEY_ENTER", "ENTER", _TSTR("button_ok"));

        App::Overlays().Push(dialog);
    }
}

static void showDeleteOverlay(Hotkeys::Id id, Callback cb) {
    auto dialog = std::make_shared<DialogOverlay>();

    std::string message = _TSTR("hotkeys_delete_binding_message");
    str::ReplaceAll(message, "{{key}}", Hotkeys::Name(id).c_str());
    str::ReplaceAll(message, "{{default}}", cursespp::key::Label(Hotkeys::Default(id)).c_str());

    (*dialog)
        .SetTitle(_TSTR("hotkeys_delete_binding_title"))
        .SetMessage(message)
        .AddButton("^[", "ESC", _TSTR("button_no"))
        .AddButton(
            "KEY_ENTER",
            "ENTER",
            _TSTR("button_yes"),
            [id, cb](const std::string& str) {
                Hotkeys::Set(id, Hotkeys::Default(id));
                if (cb) { cb(); }
            });

    App::Overlays().Push(dialog);
}

HotkeysLayout::HotkeysLayout() {
    this->adapter = std::make_shared<HotkeysAdapter>();

    this->adapter->SetItemDecorator([this](ScrollableWindow*, size_t index, size_t, Entry) -> Color {
        if (this->listWindow->GetSelectedIndex() == index) {
            return Color::ListItemHighlighted;
        }
        return Color::Default;
    });

    this->listWindow = std::make_shared<ListWindow>();
    this->listWindow->SetFrameVisible(true);
    this->listWindow->SetAdapter(this->adapter);
    this->listWindow->SetFrameTitle(_TSTR("hotkeys_title"));
    this->listWindow->EntryActivated.connect(this, &HotkeysLayout::OnEntryActivated);
    this->listWindow->SetFocusOrder(0);
    this->AddWindow(this->listWindow);

    this->filter = std::make_shared<TextInput>(TextInput::InputSearch);
    this->filter->SetHint(_TSTR("search_filter_hint"));
    this->filter->SetFocusOrder(1);
    this->filter->SetEnterEnabled(false);
    this->filter->TextChanged.connect(this, &HotkeysLayout::OnFilterChanged);
    this->AddWindow(this->filter);
}

void HotkeysLayout::OnFilterChanged(TextInput*, std::string text) {
    this->adapter->Filter(text);
    this->listWindow->OnAdapterChanged();
    this->listWindow->ScrollToTop();
    this->listWindow->SetSelectedIndex(this->adapter->GetEntryCount() ? 0 : ListWindow::NO_SELECTION);
}

void HotkeysLayout::RefreshBindings() {
    /* a new key can stop matching the current filter. */
    this->adapter->Filter(this->filter->GetText());
    this->listWindow->OnAdapterChanged();
    this->SetShortcutsWindow(this->shortcuts);
}

void HotkeysLayout::OnEntryActivated(cursespp::ListWindow*, size_t index) {
    const auto id = this->adapter->IdAt(index);
    ReassignHotkeyOverlay::Show(id, [this, id](std::string key) {
        checkConflictAndSave(id, key, [this]() {
            this->RefreshBindings();
        });
    });
}

void HotkeysLayout::SetShortcutsWindow(ShortcutsWindow* shortcuts) {
    this->shortcuts = shortcuts;

    if (shortcuts) {
        shortcuts->RemoveAll();
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::HotkeysFilter), _TSTR("shortcuts_filter"));

        shortcuts->AddShortcut(
            Hotkeys::Get(Hotkeys::HotkeysResetToDefault),
            _TSTR("hotkeys_reset_defaults"));

        shortcuts->AddShortcut(
            Hotkeys::Get(Hotkeys::HotkeysBackup),
            _TSTR("hotkeys_backup"));

        shortcuts->AddShortcut(
            Hotkeys::Get(Hotkeys::NavigateLibrary),
            _TSTR("shortcuts_library"));

        shortcuts->AddShortcut(
            Hotkeys::Get(Hotkeys::NavigateSettings),
            _TSTR("shortcuts_settings"));

        shortcuts->AddShortcut(App::Instance().GetQuitKey(), _TSTR("shortcuts_quit"));

        shortcuts->SetChangedCallback([this](std::string key) {
            this->KeyPress(key);
        });
    }
}

bool HotkeysLayout::KeyPress(const std::string& kn) {
    if (Hotkeys::Is(Hotkeys::HotkeysFilter, kn)) {
        this->SetFocus(this->filter);
        return true;
    }
    if (kn == "^[" || kn == "ESC") {
        this->filter->SetText("");
        this->SetFocus(this->listWindow);
        return true;
    }
    if (this->filter->IsFocused() && (kn == "KEY_ENTER" || Hotkeys::Is(Hotkeys::Down, kn))) {
        if (this->adapter->GetEntryCount()) {
            this->SetFocus(this->listWindow);
        }
        return true;
    }

    const auto refresh = [this]() {
        this->RefreshBindings();
    };
    if (kn == "KEY_DC" && this->listWindow->IsFocused()) {
        const auto index = this->listWindow->GetSelectedIndex();
        if (index != ListWindow::NO_SELECTION) {
            showDeleteOverlay(this->adapter->IdAt(index), refresh);
            return true;
        }
    }
    else if (Hotkeys::Is(Hotkeys::HotkeysResetToDefault, kn)) {
        confirmResetHotkeys(refresh);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::HotkeysBackup, kn)) {
        backupAndShowDialog();
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::NavigateSettings, kn)) {
        this->Broadcast(message::JumpToSettings);
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::NavigateLibrary, kn)) {
        this->Broadcast(message::JumpToLibrary);
        return true;
    }

    return LayoutBase::KeyPress(kn);
}

void HotkeysLayout::OnLayout() {
    constexpr int filterHeight = 3;
    const int width = this->GetWidth();
    const int listHeight = std::max(0, this->GetHeight() - filterHeight);
    this->listWindow->MoveAndResize(0, 0, width, listHeight);
    this->filter->MoveAndResize(width / 4, listHeight, width / 2, filterHeight);
}
