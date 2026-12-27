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

#include <cursespp/App.h>
#include <cursespp/Colors.h>
#include <cursespp/DialogOverlay.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <cursespp/InputOverlay.h>
#include <cursespp/Screen.h>
#include <cursespp/SingleLineEntry.h>
#include <cursespp/SchemaOverlay.h>
#include <cursespp/AppLayout.h>

#include <musikcore/common/InternalSettingKeys.h>
#include <musikcore/output.hpp>
#include <musikcore/locale.hpp>
#include <musikcore/common/version.h>
#include <musikcube-revision.h>

#include <app/util/Hotkeys.h>
#include <app/util/Messages.h>
#include <app/util/LibraryMode.h>
#include <app/util/SettingKeys.h>
#include <app/overlay/ColorThemeOverlay.h>
#include <app/overlay/LastFmOverlay.h>
#include <app/overlay/SettingsOverlays.h>
#include <app/overlay/PlaybackOverlays.h>
#include <app/overlay/PluginOverlay.h>
#include <app/overlay/ServerOverlay.h>
#include <app/overlay/PreampOverlay.h>
#include <app/util/Rating.h>

#include "SettingsLayout.h"

#include <algorithm>

using namespace musik;
using namespace musik::core;
using namespace musik::core::sdk;
using namespace musik::cube;
using namespace cursespp;

#define ENABLE_COLOR_THEME_SELECTION

#if !defined(WIN32) || defined(PDCURSES_WINCON)
#define ENABLE_UNIX_TERMINAL_OPTIONS
#endif

#if defined(ENABLE_UNIX_TERMINAL_OPTIONS) || (defined(PDCURSES_WINGUI) && defined(PDC_WINGUI_ACRYLIC))
#define ENABLE_BACKGROUND_TRANSPARENCY
#endif

#ifdef WIN32
#define ENABLE_MINIMIZE_TO_TRAY
#endif

constexpr int kLabelHeight = 1;

#define TOP(w) w->GetY()
#define BOTTOM(w) (w->GetY() + w->GetHeight())
#define LEFT(w) w->GetX()
#define RIGHT(w) (w->GetX() + w->GetWidth())

#ifdef __arm__
static const int DEFAULT_MAX_INDEXER_THREADS = 2;
#else
static const int DEFAULT_MAX_INDEXER_THREADS = 4;
#endif

using EntryPtr = IScrollAdapter::EntryPtr;

static const std::string arrow = "> ";

static std::vector<api::SettingField> advancedSettings(const api::Settings& prefs) {
    std::vector<api::SettingField> fields;
    const auto addBool = [&](const std::string& key, bool fallback) {
        fields.push_back({ key, prefs.GetBool(key, fallback) });
    };
    const auto addInt = [&](const std::string& key, int32_t fallback) {
        fields.push_back({ key, prefs.GetInt(key, fallback),
            static_cast<double>(std::numeric_limits<int32_t>::min()),
            static_cast<double>(std::numeric_limits<int32_t>::max()) });
    };
    const auto addText = [&](const std::string& key, std::string_view fallback) {
        api::SettingField field { key, prefs.GetString(key, fallback) };
        field.allowEmpty = !fallback.empty();
        fields.push_back(std::move(field));
    };

#ifndef DISABLE_UPDATE_CHECK
    addBool(cube::prefs::keys::AutoUpdateCheck, false);
#endif
#ifdef ENABLE_MINIMIZE_TO_TRAY
    addBool(cube::prefs::keys::MinimizeToTray, false);
    addBool(cube::prefs::keys::StartMinimized, false);
#endif
#if defined(PDCURSES_WINGUI) && defined(PDC_WINGUI_GRID_BORDERS)
    addBool(cube::prefs::keys::ContinuousBoxBorders, cube::prefs::defaults::ContinuousBoxBorders);
#endif
    addBool(cube::prefs::keys::AutoHideCommandBar, false);
    addInt(MC_SETTING_KEY_REMOTE_LIBRARY_LATENCY_TIMEOUT_MS, 5000);
    addBool(MC_SETTING_KEY_REMOTE_LIBRARY_IGNORE_VERSION_MISMATCH, false);
    addInt(MC_SETTING_KEY_PLAYBACK_TRACK_QUERY_TIMEOUT_MS, 5000);
    fields.push_back({
        .key = MC_SETTING_KEY_CROSSFADE_DURATION_MS,
        .value = core::prefs::CrossfadeDurationMs(
            prefs.GetInt(MC_SETTING_KEY_CROSSFADE_DURATION_MS, core::prefs::DefaultCrossfadeDurationMs)),
        .minimum = core::prefs::MinCrossfadeDurationMs,
        .maximum = core::prefs::MaxCrossfadeDurationMs,
    });
    addBool(MC_SETTING_KEY_ASYNC_TRACK_LIST_QUERIES, true);
    addBool(cube::prefs::keys::DisableRatingColumn, false);
    addBool(cube::prefs::keys::ShowFilenameForUntitledTracks, false);
    addBool(cube::prefs::keys::DisableWindowTitleUpdates, cube::prefs::defaults::DisableWindowTitleUpdates);
    addText(cube::prefs::keys::RatingPositiveChar, kFilledStar);
    addText(cube::prefs::keys::RatingNegativeChar, kEmptyStar);
    addBool(MC_SETTING_KEY_INDEXER_LOG_ENABLED, false);
    addInt(MC_SETTING_KEY_INDEXER_THREAD_COUNT, DEFAULT_MAX_INDEXER_THREADS);
    addInt(MC_SETTING_KEY_INDEXER_TRANSACTION_INTERVAL, 300);
    addText(MC_SETTING_KEY_AUDDIO_API_TOKEN, "");
    addBool(MC_SETTING_KEY_RESUME_PLAYBACK_ON_STARTUP, false);

    const auto modes = AvailableLibraryModes();
    if (std::ranges::find(modes, LibraryMode::LocalViaDaemon) != modes.end()) {
        fields.push_back({
            .key = MC_SETTING_KEY_DAEMON_RESCAN_INTERVAL_SECONDS,
            .value = std::max(0, prefs.GetInt(MC_SETTING_KEY_DAEMON_RESCAN_INTERVAL_SECONDS, 0)),
            .minimum = 0,
            .maximum = std::numeric_limits<int32_t>::max(),
        });
        const auto& key = cube::prefs::keys::DaemonExecutablePath;
        api::SettingField field { key, prefs.GetString(key) };
        field.allowEmpty = true;
        fields.push_back(std::move(field));
    }
    return fields;
}

static std::string getOutputDeviceName(const api::OutputConfiguration& output) {
    return output.selectedDevice.name.empty()
        ? _TSTR("settings_output_device_default")
        : output.selectedDevice.name;
}

SettingsLayout::SettingsLayout(
    cursespp::App& app,
    api::Context& musikcore)
: LayoutBase()
, app(app)
, musikcore(musikcore) {
    this->UpdateServerAvailability();
    this->InitializeWindows();
}

SettingsLayout::~SettingsLayout() {
    updateCheck.Cancel();
}

void SettingsLayout::OnCheckboxChanged(cursespp::Checkbox* cb, bool checked) {
    if (cb == syncOnStartupCheckbox.get()) {
        this->prefs.SetBool(MC_SETTING_KEY_SYNC_ON_STARTUP, checked);
        this->prefs.Save();
    }
    else if (cb == removeCheckbox.get()) {
        this->prefs.SetBool(MC_SETTING_KEY_REMOVE_MISSING_FILES, checked);
        this->prefs.Save();
    }
    else if (cb == dotfileCheckbox.get()) {
        this->localLibraryLayout->ToggleShowDotFiles();
    }
#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    else if (cb == paletteCheckbox.get()) {
        ColorThemeOverlay::Show256ColorsInfo(
            checked,
            [this]() {
                this->LoadSettings();
            });
    }
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    else if (cb == enableTransparencyCheckbox.get()) {
        auto bgType = checked ? Colors::Inherit : Colors::Theme;
        prefs.SetBool(cube::prefs::keys::InheritBackgroundColor, checked);
        app.SetColorBackgroundType(bgType);
    }
#endif
    else if (cb == saveSessionCheckbox.get()) {
        this->prefs.SetBool(MC_SETTING_KEY_SAVE_SESSION_ON_EXIT, checked);
    }
}

void SettingsLayout::OnLibraryTypeDropdownActivated(cursespp::TextLabel* label) {
    SettingsOverlays::ShowLibraryTypeOverlay(GetLibraryMode(this->musikcore, this->prefs),
        [this](LibraryMode mode) {
            const bool enteringDaemon = mode == LibraryMode::LocalViaDaemon &&
                GetLibraryMode(this->musikcore, this->prefs) != mode;
            const auto result = SelectLibraryMode(this->musikcore, this->prefs, mode);
            this->LoadSettings();
            if (result != MC_OK) {
                ShowLibraryModeError();
            }
            else if (mode == LibraryMode::Remote) {
                this->OnRemoteConnectionActivated(nullptr);
            }
            else if (enteringDaemon) {
                ShowLocalDaemonInformation();
            }
        });
}

void SettingsLayout::OnRemoteConnectionActivated(TextLabel*) {
    App::Overlays().Push(std::make_shared<RemoteLibrarySettingsLayout>(this->musikcore));
}

void SettingsLayout::OnLocaleDropdownActivate(cursespp::TextLabel* label) {
    SettingsOverlays::ShowLocaleOverlay([this](){ this->LoadSettings(); });
}

void SettingsLayout::OnOutputDriverDropdownActivated(cursespp::TextLabel* label) {
    const auto currentName = api::ReadOutputConfiguration(this->musikcore).selectedDriver;

    PlaybackOverlays::ShowOutputDriverOverlay(this->musikcore,
        [this, currentName] {
            const auto newName = api::ReadOutputConfiguration(this->musikcore).selectedDriver;

            if (currentName != newName) {
                this->LoadSettings();
                api::ReloadOutput(this->musikcore);
            }
        });
}

void SettingsLayout::OnOutputDeviceDropdownActivated(cursespp::TextLabel* label) {
    const auto currentDevice = api::ReadOutputConfiguration(this->musikcore).selectedDevice;
    PlaybackOverlays::ShowOutputDeviceOverlay(this->musikcore, [this, currentDevice] {
        const auto selected = api::ReadOutputConfiguration(this->musikcore).selectedDevice;
        if (currentDevice.id != selected.id) {
            this->LoadSettings();
            api::ReloadOutput(this->musikcore);
        }
    });
}

void SettingsLayout::OnReplayGainDropdownActivated(cursespp::TextLabel* label) {
    PreampOverlay::Show(this->musikcore, [this]() { this->LoadSettings(); });
}

void SettingsLayout::OnTransportDropdownActivate(cursespp::TextLabel* label) {
    PlaybackOverlays::ShowTransportOverlay(this->musikcore, [this] {
        api::ReloadOutput(this->musikcore);
        this->LoadSettings();
    });
}

void SettingsLayout::OnLastFmDropdownActivate(cursespp::TextLabel* label) {
    LastFmOverlay::Start(this->musikcore);
}

void SettingsLayout::OnPluginsDropdownActivate(cursespp::TextLabel* label) {
    PluginOverlay::Show(this->musikcore);
}

void SettingsLayout::OnHotkeyDropdownActivate(cursespp::TextLabel* label) {
    this->Broadcast(message::JumpToHotkeys);
}

void SettingsLayout::OnServerDropdownActivate(cursespp::TextLabel* label) {
    ServerOverlay::ShowOverlay(this->musikcore);
}

void SettingsLayout::OnAdvancedSettingsActivate(cursespp::TextLabel* label) {
    SchemaOverlay::Show(
        _TSTR("settings_advanced_settings"),
        advancedSettings(this->prefs),
        [this](const std::string& key, const api::SettingValue& value) {
            try {
                this->prefs.Write({ std::visit([key](const auto& item) { return api::Setting(key.c_str(), item); }, value) });
                return this->prefs.Save();
            }
            catch (const api::Error& error) {
                return error.Result();
            }
        },
        [this](bool) {
            auto prefs = this->prefs;
            namespace keys = cube::prefs::keys;
            this->app.SetMinimizeToTray(prefs.GetBool(keys::MinimizeToTray, false));
#if defined(PDCURSES_WINGUI) && defined(PDC_WINGUI_GRID_BORDERS)
            PDC_set_grid_borders(prefs.GetBool(keys::ContinuousBoxBorders, cube::prefs::defaults::ContinuousBoxBorders));
#endif
            const bool autoHideCommandBar = prefs.GetBool(keys::AutoHideCommandBar, false);
            dynamic_cast<AppLayout*>(this->app.GetLayout().get())->SetAutoHideCommandBar(autoHideCommandBar);
            updateDefaultRatingSymbols();
        });
}

void SettingsLayout::OnUpdateDropdownActivate(cursespp::TextLabel* label) {
#ifndef DISABLE_UPDATE_CHECK
    updateCheck.Run([](bool updateRequired, std::string version, std::string url) {
        if (updateRequired) {
            UpdateCheck::ShowUpgradeAvailableOverlay(version, url, false);
        }
        else {
            UpdateCheck::ShowNoUpgradeFoundOverlay();
        }
    });
#endif
}

void SettingsLayout::OnThemeDropdownActivate(cursespp::TextLabel* label) {
    ColorThemeOverlay::Show([this]() { this->LoadSettings(); });
}

void SettingsLayout::OnLayout() {
    int y = this->GetY();
    const int cx = this->GetWidth(), cy = this->GetHeight();

    /* top row (library config) */
    this->libraryTypeDropdown->MoveAndResize(1, 1, cx / 2 - 1, kLabelHeight);
    int optionsY = BOTTOM(this->libraryTypeDropdown) + 1;
    const auto mode = GetLibraryMode(this->musikcore, this->prefs);
    if (mode == LibraryMode::Local) {
        this->remoteConnectionDropdown->Hide();
        this->localLibraryLayout->MoveAndResize(3, 2, cx - 6, std::min(10, cy / 2));
        this->localLibraryLayout->Show();
        optionsY = BOTTOM(this->localLibraryLayout) + 1;
    }
    else {
        this->localLibraryLayout->Hide();
        if (mode == LibraryMode::Remote) {
            this->remoteConnectionDropdown->MoveAndResize(3, BOTTOM(this->libraryTypeDropdown), cx - 4, kLabelHeight);
            this->remoteConnectionDropdown->Show();
            optionsY = BOTTOM(this->remoteConnectionDropdown) + 1;
        }
        else {
            this->remoteConnectionDropdown->Hide();
        }
    }

    /* bottom row (dropdowns, checkboxes) */
    const int columnCx = (cx - 5) / 2; /* 3 = left + right + middle padding */
    const int column1 = 1;
    const int column2 = columnCx + 3;

    y = optionsY;
    this->localeDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
    this->outputDriverDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
    this->outputDeviceDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
    this->replayGainDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
    this->transportDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
    this->lastFmDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
#ifdef ENABLE_COLOR_THEME_SELECTION
    this->themeDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
#endif
    this->hotkeyDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);

    if (this->serverAvailable) {
        if (mode == LibraryMode::LocalViaDaemon) {
            this->serverDropdown->Hide();
        }
        else {
            this->serverDropdown->MoveAndResize(column1, y++, columnCx, kLabelHeight);
            this->serverDropdown->Show();
        }
    }

    y = optionsY;
#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    this->paletteCheckbox->MoveAndResize(column2, y++, columnCx, kLabelHeight);
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    this->enableTransparencyCheckbox->MoveAndResize(column2, y++, columnCx, kLabelHeight);
#endif
    this->dotfileCheckbox->MoveAndResize(column2, y++, columnCx, kLabelHeight);
    this->syncOnStartupCheckbox->MoveAndResize(column2, y++, columnCx, kLabelHeight);
    this->removeCheckbox->MoveAndResize(column2, y++, columnCx, kLabelHeight);
    this->saveSessionCheckbox->MoveAndResize(column2, y++, columnCx, kLabelHeight);
    this->pluginsDropdown->MoveAndResize(column2, y++, columnCx, kLabelHeight);
    this->advancedDropdown->MoveAndResize(column2, y++, columnCx, kLabelHeight);
#ifndef DISABLE_UPDATE_CHECK
    this->updateDropdown->MoveAndResize(column2, y++, columnCx, kLabelHeight);
#endif
    this->appVersion->MoveAndResize(0, cy - 1, cx, kLabelHeight);
}

void SettingsLayout::CreateCheckbox(std::shared_ptr<Checkbox>& cb, const std::string& caption) {
    cb = std::make_shared<Checkbox>();
    cb->SetText(caption);
    cb->CheckChanged.connect(this, &SettingsLayout::OnCheckboxChanged);
}

void SettingsLayout::InitializeWindows() {
    this->SetFrameVisible(false);

    this->remoteConnectionDropdown = std::make_shared<TextLabel>();
    this->remoteConnectionDropdown->SetText(arrow + _TSTR("settings_configure_remote_connection"));
    this->remoteConnectionDropdown->Activated.connect(this, &SettingsLayout::OnRemoteConnectionActivated);

    this->libraryTypeDropdown = std::make_shared<TextLabel>();
    this->libraryTypeDropdown->Activated.connect(this, &SettingsLayout::OnLibraryTypeDropdownActivated);

    this->localLibraryLayout = std::make_shared<LocalLibrarySettingsLayout>(this->musikcore);

    this->localeDropdown = std::make_shared<TextLabel>();
    this->localeDropdown->Activated.connect(this, &SettingsLayout::OnLocaleDropdownActivate);

    this->outputDriverDropdown = std::make_shared<TextLabel>();
    this->outputDriverDropdown->Activated.connect(this, &SettingsLayout::OnOutputDriverDropdownActivated);

    this->outputDeviceDropdown = std::make_shared<TextLabel>();
    this->outputDeviceDropdown->Activated.connect(this, &SettingsLayout::OnOutputDeviceDropdownActivated);

    this->replayGainDropdown = std::make_shared<TextLabel>();
    this->replayGainDropdown->Activated.connect(this, &SettingsLayout::OnReplayGainDropdownActivated);

    this->transportDropdown = std::make_shared<TextLabel>();
    this->transportDropdown->Activated.connect(this, &SettingsLayout::OnTransportDropdownActivate);

    this->lastFmDropdown = std::make_shared<TextLabel>();
    this->lastFmDropdown->SetText(arrow + _TSTR("settings_last_fm"));
    this->lastFmDropdown->Activated.connect(this, &SettingsLayout::OnLastFmDropdownActivate);

#ifdef ENABLE_COLOR_THEME_SELECTION
    this->themeDropdown = std::make_shared<TextLabel>();
    this->themeDropdown->SetText(arrow + _TSTR("settings_color_theme") + _TSTR("settings_default_theme_name"));
    this->themeDropdown->Activated.connect(this, &SettingsLayout::OnThemeDropdownActivate);
#endif

    this->hotkeyDropdown = std::make_shared<TextLabel>();
    this->hotkeyDropdown->SetText(arrow + _TSTR("settings_hotkey_tester"));
    this->hotkeyDropdown->Activated.connect(this, &SettingsLayout::OnHotkeyDropdownActivate);

    this->pluginsDropdown = std::make_shared<TextLabel>();
    this->pluginsDropdown->SetText(arrow + _TSTR("settings_enable_disable_plugins"));
    this->pluginsDropdown->Activated.connect(this, &SettingsLayout::OnPluginsDropdownActivate);

    if (this->serverAvailable) {
        this->serverDropdown = std::make_shared<TextLabel>();
        this->serverDropdown->SetText(arrow + _TSTR("settings_server_setup"));
        this->serverDropdown->Activated.connect(this, &SettingsLayout::OnServerDropdownActivate);
    }

#ifndef DISABLE_UPDATE_CHECK
    this->updateDropdown = std::make_shared<TextLabel>();
    this->updateDropdown->SetText(arrow + _TSTR("settings_check_for_updates"));
    this->updateDropdown->Activated.connect(this, &SettingsLayout::OnUpdateDropdownActivate);
#endif

    this->advancedDropdown = std::make_shared<TextLabel>();
    this->advancedDropdown->SetText(arrow + _TSTR("settings_advanced_settings"));
    this->advancedDropdown->Activated.connect(this, &SettingsLayout::OnAdvancedSettingsActivate);

    this->CreateCheckbox(this->dotfileCheckbox, _TSTR("settings_show_dotfiles"));
    this->CreateCheckbox(this->syncOnStartupCheckbox, _TSTR("settings_sync_on_startup"));
    this->CreateCheckbox(this->removeCheckbox, _TSTR("settings_remove_missing"));

#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    this->CreateCheckbox(this->paletteCheckbox, _TSTR("settings_degrade_256"));
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    this->CreateCheckbox(this->enableTransparencyCheckbox, _TSTR("settings_enable_transparency"));
#endif
    this->CreateCheckbox(this->saveSessionCheckbox, _TSTR("settings_save_session_on_exit"));

    this->appVersion = std::make_shared<TextLabel>();
    this->appVersion->SetContentColor(Color::TextDisabled);
    this->appVersion->SetAlignment(text::AlignCenter);

    int order = 0;
    this->libraryTypeDropdown->SetFocusOrder(order++);
    this->remoteConnectionDropdown->SetFocusOrder(order++);
    this->localLibraryLayout->SetFocusOrder(order++);
    this->localeDropdown->SetFocusOrder(order++);
    this->outputDriverDropdown->SetFocusOrder(order++);
    this->outputDeviceDropdown->SetFocusOrder(order++);
    this->replayGainDropdown->SetFocusOrder(order++);
    this->transportDropdown->SetFocusOrder(order++);
    this->lastFmDropdown->SetFocusOrder(order++);
#ifdef ENABLE_COLOR_THEME_SELECTION
    this->themeDropdown->SetFocusOrder(order++);
#endif
    this->hotkeyDropdown->SetFocusOrder(order++);

    if (this->serverAvailable) {
        this->serverDropdown->SetFocusOrder(order++);
    }

#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    this->paletteCheckbox->SetFocusOrder(order++);
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    this->enableTransparencyCheckbox->SetFocusOrder(order++);
#endif
    this->dotfileCheckbox->SetFocusOrder(order++);
    this->syncOnStartupCheckbox->SetFocusOrder(order++);
    this->removeCheckbox->SetFocusOrder(order++);
    this->saveSessionCheckbox->SetFocusOrder(order++);
    this->pluginsDropdown->SetFocusOrder(order++);
    this->advancedDropdown->SetFocusOrder(order++);
#ifndef DISABLE_UPDATE_CHECK
    this->updateDropdown->SetFocusOrder(order++);
#endif

    this->AddWindow(this->libraryTypeDropdown);
    this->AddWindow(this->remoteConnectionDropdown);
    this->AddWindow(this->localLibraryLayout);
    this->AddWindow(this->localeDropdown);
    this->AddWindow(this->outputDriverDropdown);
    this->AddWindow(this->outputDeviceDropdown);
    this->AddWindow(this->replayGainDropdown);
    this->AddWindow(this->transportDropdown);
    this->AddWindow(this->lastFmDropdown);

#ifdef ENABLE_COLOR_THEME_SELECTION
    this->AddWindow(this->themeDropdown);
#endif

    if (this->serverAvailable) {
        this->AddWindow(this->serverDropdown);
    }

#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    this->AddWindow(this->paletteCheckbox);
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    this->AddWindow(this->enableTransparencyCheckbox);
#endif
    this->AddWindow(this->hotkeyDropdown);

    this->AddWindow(this->dotfileCheckbox);
    this->AddWindow(this->syncOnStartupCheckbox);
    this->AddWindow(this->removeCheckbox);
    this->AddWindow(this->saveSessionCheckbox);
    this->AddWindow(this->pluginsDropdown);
    this->AddWindow(this->advancedDropdown);
#ifndef DISABLE_UPDATE_CHECK
    this->AddWindow(this->updateDropdown);
#endif
    this->AddWindow(this->appVersion);
}

void SettingsLayout::SetShortcutsWindow(ShortcutsWindow* shortcuts) {
    if (shortcuts) {
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateSettings), _TSTR("shortcuts_settings"));
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateLibrary), _TSTR("shortcuts_library"));
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateConsole), _TSTR("shortcuts_console"));
        shortcuts->AddShortcut(App::Instance().GetQuitKey(), _TSTR("shortcuts_quit"));

        shortcuts->SetChangedCallback([this](std::string key) {
            if (Hotkeys::Is(Hotkeys::NavigateConsole, key)) {
                this->Broadcast(message::JumpToConsole);
            }
            if (Hotkeys::Is(Hotkeys::NavigateLibrary, key)) {
                this->Broadcast(message::JumpToLibrary);
            }
            else if (key == App::Instance().GetQuitKey()) {
                app.Quit();
            }
            this->KeyPress(key);
        });

        shortcuts->SetActive(Hotkeys::Get(Hotkeys::NavigateSettings));
    }
}

void SettingsLayout::OnVisibilityChanged(bool visible) {
    LayoutBase::OnVisibilityChanged(visible);

    if (visible) {
        this->LoadSettings();
        SettingsOverlays::CheckShowFirstRunDialog();
    }
}

void SettingsLayout::OnAddedToParent(IWindow* parent) {
    MessageQueue().RegisterForBroadcasts(this->shared_from_this());
}

void SettingsLayout::OnRemovedFromParent(IWindow* parent) {
    MessageQueue().UnregisterForBroadcasts(this);
}

void SettingsLayout::LoadSettings() {

    this->syncOnStartupCheckbox->SetChecked(this->prefs.GetBool(MC_SETTING_KEY_SYNC_ON_STARTUP, true));
    this->removeCheckbox->SetChecked(this->prefs.GetBool(MC_SETTING_KEY_REMOVE_MISSING_FILES, true));

    /* locale */
    this->localeDropdown->SetText(arrow + _TSTR("settings_selected_locale") + musik::core::api::ReadSelectedLocale());

    /* color theme */
    const bool disableCustomColors = this->prefs.GetBool(cube::prefs::keys::DisableCustomColors);
    std::string colorTheme = this->prefs.GetString(cube::prefs::keys::ColorTheme);

    if (colorTheme == "" && !disableCustomColors) {
        colorTheme = _TSTR("settings_default_theme_name");
    }
    else if (disableCustomColors) {
        colorTheme = _TSTR("settings_8color_theme_name");
    }

#ifdef ENABLE_COLOR_THEME_SELECTION
    this->themeDropdown->SetText(arrow + _TSTR("settings_color_theme") + colorTheme);
#endif

#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    this->paletteCheckbox->SetChecked(this->prefs.GetBool(cube::prefs::keys::UsePaletteColors, true));
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    this->enableTransparencyCheckbox->SetChecked(this->prefs.GetBool(cube::prefs::keys::InheritBackgroundColor, false));
#endif

    this->saveSessionCheckbox->SetChecked(this->prefs.GetBool(MC_SETTING_KEY_SAVE_SESSION_ON_EXIT, true));

    /* output driver */
    const auto output = api::ReadOutputConfiguration(this->musikcore);
    this->outputDriverDropdown->SetText(arrow + _TSTR("settings_output_driver") + output.selectedDriver);

    /* output device */
    const auto deviceName = getOutputDeviceName(output);
    this->outputDeviceDropdown->SetText(arrow + _TSTR("settings_output_device") + deviceName);

    /* replay gain */
    this->replayGainDropdown->SetText(arrow + _TSTR("settings_preamp"));

    /* transport type */
    std::string transportName =
        output.transport == MC_OUTPUT_GAPLESS
            ? _TSTR("settings_transport_type_gapless")
            : _TSTR("settings_transport_type_crossfade");

    this->transportDropdown->SetText(arrow + _TSTR("settings_transport_type") + transportName);

    /* library type */
    const auto mode = GetLibraryMode(this->musikcore, this->prefs);
    const auto libraryTypeLabel = _TSTR(LibraryModeLabel(mode));

    this->libraryTypeDropdown->SetText(arrow + _TSTR("settings_library_type") + libraryTypeLabel);

    this->localLibraryLayout->LoadSettings();

    /* version, status */
    std::string version = u8fmt("%s %s", MUSIKCUBE_VERSION, MUSIKCUBE_VERSION_COMMIT_HASH);
    this->appVersion->SetText(u8fmt(_TSTR("console_version"), version.c_str()));

    this->Layout();
}

void SettingsLayout::UpdateServerAvailability() {
    this->serverAvailable = ServerOverlay::Available(this->musikcore);
}
