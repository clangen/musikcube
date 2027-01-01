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
#include <app/util/OpenUrl.h>

#include "SettingsOverlays.h"

#include <app/util/Locale.h>
#include <musikcore/settings.hpp>
#include <musikcore/common/String.h>

#include <app/util/SettingKeys.h>
#include <shared/SettingKeys.h>
#include <app/util/Hotkeys.h>

#include <cursespp/App.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/DialogOverlay.h>

#include <chrono>

namespace setting = musik::appprefs::keys;
using namespace musik;
using namespace musik::core;
using namespace musik::core::sdk;
using namespace musik::cube;
using namespace cursespp;
using namespace std::chrono;

using Callback = std::function<void()>;

static const std::string kTlsInfoUrl = "https://github.com/clangen/musikcube/wiki/ssl-server-setup";
constexpr int64_t kTlsWarningCooldownMs = 20000;
int64_t lastTlsWarningTime = 0;

static void showNeedsRestart(Callback cb = Callback()) {
    auto dialog = std::make_shared<DialogOverlay>();

    (*dialog)
        .SetTitle(_TSTR("default_overlay_title"))
        .SetMessage(_TSTR("settings_needs_restart"))
        .AddButton("KEY_ENTER", "ENTER", _TSTR("button_ok"), [cb](std::string key) {
            if (cb) {
                cb();
            }
        });

    App::Overlays().Push(dialog);
}

void musik::cube::SettingsOverlays::ShowLocaleOverlay(std::function<void()> callback) {
    using Adapter = cursespp::SimpleScrollAdapter;
    using ListOverlay = cursespp::ListOverlay;

    const auto currentLocale = musik::core::api::ReadSelectedLocale();
    auto allLocales = musik::core::api::ReadLocales();

    auto adapter = std::make_shared<Adapter>();
    adapter->SetSelectable(true);

    int selectedIndex = 0;
    for (size_t i = 0; i < allLocales.size(); i++) {
        adapter->AddEntry(allLocales[i]);
        if (allLocales[i] == currentLocale) {
            selectedIndex = narrow_cast<int>(i);
        }
    }

    auto dialog = std::make_shared<ListOverlay>();

    dialog->SetAdapter(adapter)
        .SetTitle(_TSTR("locale_overlay_select_title"))
        .SetSelectedIndex(selectedIndex)
        .SetItemSelectedCallback(
            [callback, currentLocale, allLocales = std::move(allLocales)]
            (ListOverlay* overlay, IScrollAdapterPtr adapter, size_t index) {
                if (index < allLocales.size() && allLocales[index] != currentLocale &&
                    musik::core::api::SelectLocale(allLocales[index]) == MC_OK)
                {
                    showNeedsRestart(callback);
                }
            });

    cursespp::App::Overlays().Push(dialog);
}

void musik::cube::SettingsOverlays::CheckShowFirstRunDialog() {
    auto prefs = api::Settings { MC_SETTINGS_APPLICATION };

    if (!prefs.GetBool(cube::prefs::keys::FirstRunSettingsDisplayed)) {
        auto dialog = std::make_shared<DialogOverlay>();

        std::string message = u8fmt(
            _TSTR("settings_first_run_dialog_body"),
            Hotkeys::Get(Hotkeys::NavigateLibrary).c_str(),
            Hotkeys::Get(Hotkeys::NavigateConsole).c_str());

        (*dialog)
            .SetTitle(_TSTR("settings_first_run_dialog_title"))
            .SetMessage(message)
            .AddButton(
                "KEY_ENTER",
                "ENTER",
                _TSTR("button_ok"),
                [prefs](std::string key) mutable {
                    prefs.SetBool(cube::prefs::keys::FirstRunSettingsDisplayed, true);
                });

        App::Overlays().Push(dialog);
    }
}

void musik::cube::SettingsOverlays::CheckShowTlsWarningDialog() {
    auto prefs = api::Settings { MC_SETTINGS_APPLICATION };

    if (!prefs.GetBool(setting::RemoteLibraryTlsWarningSuppressed, false)) {
        const int64_t now = duration_cast<milliseconds>(
            system_clock::now().time_since_epoch()).count();

        if (now - lastTlsWarningTime < kTlsWarningCooldownMs) {
            return;
        }

        lastTlsWarningTime = now;

        auto dialog = std::make_shared<DialogOverlay>();

        std::string message = _TSTR("settings_library_type_remote_tls_warning_overlay_message");
        str::ReplaceAll(message, "{{link}}", kTlsInfoUrl.c_str());

        (*dialog)
            .SetTitle(_TSTR("settings_library_type_remote_tls_warning_overlay_title"))
            .SetMessage(message)
            .AddButton(
                "KEY_ENTER",
                "ENTER",
                _TSTR("button_ok"))
            .AddButton(
                "o",
                "o",
                _TSTR("button_open_url"),
                [](std::string key) {
                    musik::cube::OpenUrl(kTlsInfoUrl);
                })
            .AddButton(
                "d",
                "d",
                _TSTR("button_dont_show_again"),
                [prefs](std::string key) mutable {
                    prefs.SetBool(setting::RemoteLibraryTlsWarningSuppressed, true);
                });

        App::Overlays().Push(dialog);
    }
}
