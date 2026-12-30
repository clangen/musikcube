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
#include <initializer_list>

using namespace musik;
using namespace musik::core;
using namespace musik::core::sdk;
using namespace musik::cube;
using namespace cursespp;

#if !defined(WIN32) || defined(PDCURSES_WINCON)
#define ENABLE_UNIX_TERMINAL_OPTIONS
#endif

#if defined(ENABLE_UNIX_TERMINAL_OPTIONS) || (defined(PDCURSES_WINGUI) && defined(PDC_WINGUI_ACRYLIC))
#define ENABLE_BACKGROUND_TRANSPARENCY
#endif

#ifdef WIN32
#define ENABLE_MINIMIZE_TO_TRAY
#endif

#ifdef __arm__
static const int DEFAULT_MAX_INDEXER_THREADS = 2;
#else
static const int DEFAULT_MAX_INDEXER_THREADS = 4;
#endif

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
    addBool(cube::prefs::keys::VisualizerBlackBackground, false);
    if (prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL)) {
        addInt(MC_SETTING_KEY_REMOTE_LIBRARY_LATENCY_TIMEOUT_MS, 5000);
        addBool(MC_SETTING_KEY_REMOTE_LIBRARY_IGNORE_VERSION_MISMATCH, false);
    }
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

    if (DaemonAvailable()) {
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

SettingsLayout::SettingsLayout(cursespp::App& app, api::Context& musikcore)
: app(app)
, musikcore(musikcore) {
    this->InitializeWindows();
}

SettingsLayout::~SettingsLayout() {
    this->updateCheck.Cancel();
}

void SettingsLayout::OnCheckboxChanged(cursespp::Checkbox* cb, bool checked) {
    if (cb == this->saveSessionCheckbox.get()) {
        this->prefs.SetBool(MC_SETTING_KEY_SAVE_SESSION_ON_EXIT, checked);
    }
#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    else if (cb == this->paletteCheckbox.get()) {
        ColorThemeOverlay::Show256ColorsInfo(checked, [this] { this->LoadSettings(); });
    }
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    else if (cb == this->enableTransparencyCheckbox.get()) {
        auto bgType = checked ? Colors::Inherit : Colors::Theme;
        this->prefs.SetBool(cube::prefs::keys::InheritBackgroundColor, checked);
        this->app.SetColorBackgroundType(bgType);
    }
#endif
}

void SettingsLayout::OnConfigureLocalLibrary(TextLabel*) {
    this->Broadcast(message::ConfigureLocalLibrary);
}

void SettingsLayout::OnConfigureRemoteLibraries(TextLabel*) {
    this->Broadcast(message::ConfigureRemoteLibraries);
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
    this->Arrange(this->GetFocus());
}

void SettingsLayout::Arrange(const IWindowPtr& target) {
    const int width = this->GetContentWidth();
    const int height = this->GetContentHeight();
    auto left = this->leftColumn;
    if (this->serverDropdown && this->prefs.GetBool(MC_SETTING_KEY_REMOTE_LIBRARY_CONNECT_LOCAL)) {
        this->serverDropdown->Hide();
        std::erase(left, this->serverDropdown);
    }

    const auto measure = [](const auto& column) {
        int cells = 0;
        for (const auto& label : column) {
            if (label) {
                cells = std::max(cells, bounded_int(label->Length()));
            }
        }
        return cells;
    };

    /* keep one cell for each outer margin and three between the columns. */
    const int leftWidth = measure(left);
    const int rightWidth = measure(this->rightColumn);
    const bool split = leftWidth + rightWidth + 5 <= width;
    const int divider = split ? std::clamp(width / 2, leftWidth + 4, width - rightWidth - 1) : width;
    if (!split) {
        left.push_back(nullptr);
        left.insert(left.end(), this->rightColumn.begin(), this->rightColumn.end());
    }

    const int rows = bounded_int(std::max(left.size(), this->rightColumn.size()));
    const int top = height >= rows + 3 ? 1 : 0;
    const bool version = height >= rows + 2 && bounded_int(this->appVersion->Length()) <= width;
    const int available = std::max(1, height - top - (version ? 1 : 0));
    this->scrollUp->Hide();
    this->scrollDown->Hide();

    /* only the left or combined column can exceed the minimum terminal height.
    scroll just enough to reveal the selected row without losing its neighbors. */
    const auto selected = target ? std::ranges::find(left, target) : left.end();
    const int index = selected == left.end() ? 0 : bounded_int(selected - left.begin());
    const int lastStart = std::max(0, bounded_int(left.size()) - available);
    this->firstRow = std::clamp(this->firstRow, std::max(0, index - available + 1), std::min(index, lastStart));

    const auto place = [&](const auto& column, int first, int x, int cells) {
        const int count = bounded_int(column.size());
        for (int row = 0; row < count; ++row) {
            const auto& label = column[row];
            if (!label) {
                continue;
            }
            if (row < first || row >= first + available) {
                label->Hide();
            }
            else {
                label->MoveAndResize(x, top + row - first, std::min(cells, bounded_int(label->Length())), 1);
                label->Show();
            }
        }
        if (first > 0) {
            this->scrollUp->MoveAndResize(x + cells, top, 1, 1);
            this->scrollUp->Show();
        }
        if (first + available < count) {
            this->scrollDown->MoveAndResize(x + cells, top + available - 1, 1, 1);
            this->scrollDown->Show();
        }
    };

    place(left, this->firstRow, 1, split ? divider - 3 : width - 2);
    if (split) {
        place(this->rightColumn, 0, divider, width - divider - 1);
    }
    if (version) {
        this->appVersion->MoveAndResize(0, height - 1, width, 1);
        this->appVersion->Show();
    }
    else {
        this->appVersion->Hide();
    }
    /* visibility notifications are queued. a newly revealed control must accept focus now. */
    this->IndexFocusables();
}

bool SettingsLayout::SetFocus(IWindowPtr window) {
    if (window && !window->IsVisible()) {
        this->Arrange(window);
    }
    return LayoutBase::SetFocus(window);
}

IWindowPtr SettingsLayout::MoveFocus(int direction) {
    /* the visible controls can be only a slice of the settings. walk the complete
    list in registration order so tab and the arrow keys can reach the next row. */
    const auto current = this->GetFocus();
    const int count = bounded_int(this->GetWindowCount());
    int index = current ? current->GetFocusOrder() : (direction > 0 ? -1 : 0);
    for (int i = 0; i < count; ++i) {
        index = (index + direction + count) % count;
        const auto next = this->GetWindowAt(index);
        if (next->GetFocusOrder() >= 0 && this->SetFocus(next)) {
            return next;
        }
    }
    return current;
}

IWindowPtr SettingsLayout::FocusNext() {
    return this->MoveFocus(1);
}

IWindowPtr SettingsLayout::FocusPrev() {
    return this->MoveFocus(-1);
}

void SettingsLayout::InitializeWindows() {
    this->SetFrameVisible(false);
    const auto action = [this](const std::string& caption, auto method) {
        auto label = std::make_shared<TextLabel>(arrow + caption);
        label->Activated.connect(this, method);
        return label;
    };
    const auto checkbox = [this](const std::string& caption) {
        auto check = std::make_shared<Checkbox>(caption);
        check->CheckChanged.connect(this, &SettingsLayout::OnCheckboxChanged);
        return check;
    };
    const auto group = [this](auto& column, std::initializer_list<Text> controls) {
        if (!column.empty()) {
            column.push_back(nullptr);
        }
        for (const auto& control : controls) {
            if (control) {
                control->SetFocusOrder(bounded_int(this->GetWindowCount()));
                this->AddWindow(control);
                column.push_back(control);
            }
        }
    };

    if (ServerOverlay::Available(this->musikcore)) {
        this->serverDropdown = action(_TSTR("settings_server_setup"), &SettingsLayout::OnServerDropdownActivate);
    }
    group(this->leftColumn,
        {
            action(_TSTR("settings_configure_local_library"), &SettingsLayout::OnConfigureLocalLibrary),
            this->serverDropdown,
            action(_TSTR("settings_configure_remote_libraries"), &SettingsLayout::OnConfigureRemoteLibraries),
        });

    this->outputDriverDropdown = action("", &SettingsLayout::OnOutputDriverDropdownActivated);
    this->outputDeviceDropdown = action("", &SettingsLayout::OnOutputDeviceDropdownActivated);
    this->transportDropdown = action("", &SettingsLayout::OnTransportDropdownActivate);
    group(this->leftColumn,
        {
            this->outputDriverDropdown,
            this->outputDeviceDropdown,
            action(_TSTR("settings_preamp"), &SettingsLayout::OnReplayGainDropdownActivated),
            this->transportDropdown,
        });

    this->localeDropdown = action("", &SettingsLayout::OnLocaleDropdownActivate);
    group(this->leftColumn,
        {
            this->localeDropdown,
            action(_TSTR("settings_hotkey_tester"), &SettingsLayout::OnHotkeyDropdownActivate),
            action(_TSTR("settings_last_fm"), &SettingsLayout::OnLastFmDropdownActivate),
        });

    this->themeDropdown = action("", &SettingsLayout::OnThemeDropdownActivate);
#ifdef ENABLE_UNIX_TERMINAL_OPTIONS
    this->paletteCheckbox = checkbox(_TSTR("settings_degrade_256"));
#endif
#ifdef ENABLE_BACKGROUND_TRANSPARENCY
    this->enableTransparencyCheckbox = checkbox(_TSTR("settings_enable_transparency"));
#endif
    group(this->rightColumn,
        {
            this->themeDropdown,
            this->paletteCheckbox,
            this->enableTransparencyCheckbox,
        });

    this->saveSessionCheckbox = checkbox(_TSTR("settings_save_session_on_exit"));
    group(this->rightColumn, { this->saveSessionCheckbox });
    group(this->rightColumn,
        {
            action(_TSTR("settings_enable_disable_plugins"), &SettingsLayout::OnPluginsDropdownActivate),
            action(_TSTR("settings_advanced_settings"), &SettingsLayout::OnAdvancedSettingsActivate),
        });
#ifndef DISABLE_UPDATE_CHECK
    group(this->rightColumn,
        {
            action(_TSTR("settings_check_for_updates"), &SettingsLayout::OnUpdateDropdownActivate),
        });
#endif

    this->scrollUp = std::make_shared<TextLabel>("↑");
    this->scrollDown = std::make_shared<TextLabel>("↓");
    this->AddWindow(this->scrollUp);
    this->AddWindow(this->scrollDown);
    this->appVersion = std::make_shared<TextLabel>();
    this->appVersion->SetContentColor(Color::TextDisabled);
    this->appVersion->SetAlignment(text::AlignCenter);
    this->AddWindow(this->appVersion);
}

void SettingsLayout::SetShortcutsWindow(ShortcutsWindow* shortcuts) {
    if (shortcuts) {
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateSettings), _TSTR("shortcuts_settings"));
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateLibrary), _TSTR("shortcuts_library"));
        shortcuts->AddShortcut(Hotkeys::Get(Hotkeys::NavigateConsole), _TSTR("shortcuts_console"));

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

    this->themeDropdown->SetText(arrow + _TSTR("settings_color_theme") + colorTheme);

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

    /* transport type */
    std::string transportName =
        output.transport == MC_OUTPUT_GAPLESS
            ? _TSTR("settings_transport_type_gapless")
            : _TSTR("settings_transport_type_crossfade");

    this->transportDropdown->SetText(arrow + _TSTR("settings_transport_type") + transportName);

    /* version, status */
    std::string version = u8fmt("%s %s", MUSIKCUBE_VERSION, MUSIKCUBE_VERSION_COMMIT_HASH);
    this->appVersion->SetText(u8fmt(_TSTR("console_version"), version.c_str()));
    this->Layout();
}
