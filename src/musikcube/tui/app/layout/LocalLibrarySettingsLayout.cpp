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
#include "LocalLibrarySettingsLayout.h"
#include <app/util/LibraryMode.h>
#include <app/util/Locale.h>
#include <app/util/WindowUtil.h>
#include <cursespp/Screen.h>
#include <musikcore/common/InternalSettingKeys.h>
#include <algorithm>
#include <utility>

using namespace musik::core;
using namespace musik::cube;
using namespace cursespp;

namespace {
    constexpr auto showDotfilesKey = "ShowDotfiles";
    constexpr auto saveKey = "M-s";
    constexpr auto cancelKey = "ESC";
    constexpr auto addKey = "SPACE";
    constexpr auto removeKey = "KEY_DC";

    Color highlight(ScrollableWindow* window, size_t index, size_t, IScrollAdapter::EntryPtr) {
        if (window->GetScrollPosition().logicalIndex != index) {
            return Color::Default;
        }
        return window->IsFocused() ? Color::ListItemHighlighted : Color::ListItemSelected;
    }
}

LocalLibrarySettingsLayout::LocalLibrarySettingsLayout(
    api::Context& musikcore, bool daemon, std::function<void(bool)> setDaemon)
: indexer(musikcore)
, setDaemon(std::move(setDaemon))
{
    this->SetFrameTitle(_TSTR("settings_configure_local_library"));
    int order = 0;
    const auto checkbox = [this, &order](const char* label, bool checked) {
        auto control = std::make_shared<Checkbox>();
        control->SetText(_TSTR(label));
        style(*control);
        control->SetChecked(checked);
        control->SetFocusOrder(order++);
        this->AddWindow(control);
        return control;
    };

    if (daemon) {
        /* the daemon owns the local paths until the handoff completes. */
        this->daemonNote = std::make_shared<TextLabel>(_TSTR("settings_library_daemon_paths"));
        style(*this->daemonNote);
        this->AddWindow(this->daemonNote);
    }
    else {
        const api::Settings prefs(MC_SETTINGS_APPLICATION);
        this->browseAdapter = std::make_shared<DirectoryAdapter>();
        this->browseAdapter->SetAllowEscapeRoot(false);
        this->browseAdapter->SetDotfilesVisible(prefs.GetBool(showDotfilesKey));
        this->browseAdapter->SetItemDecorator(highlight);
        this->browseList = std::make_shared<ListWindow>(this->browseAdapter);
        this->browseList->SetFrameTitle(_TSTR("shortcuts_browse"));
        this->browseList->EntryActivated.connect(this, &LocalLibrarySettingsLayout::OnDirectoryActivated);
        this->pathsAdapter = std::make_shared<SimpleScrollAdapter>();
        this->pathsAdapter->SetItemDecorator(highlight);
        this->paths = this->indexer.Paths();
        for (const auto& path : this->paths) {
            this->pathsAdapter->AddEntry(path);
        }
        this->pathsList = std::make_shared<ListWindow>(this->pathsAdapter);
        this->pathsList->SetFrameTitle(_TSTR("settings_library_paths"));
        for (const auto& list : { this->browseList, this->pathsList }) {
            style(*list, true);
            list->SetFocusOrder(order++);
            this->AddWindow(list);
        }

        this->dotfiles = checkbox("settings_show_dotfiles", prefs.GetBool(showDotfilesKey));
        this->dotfiles->CheckChanged.connect(this, &LocalLibrarySettingsLayout::OnDotfilesChanged);
        this->sync = checkbox("settings_sync_on_startup", prefs.GetBool(MC_SETTING_KEY_SYNC_ON_STARTUP, true));
        this->removeMissing =
            checkbox("settings_remove_missing", prefs.GetBool(MC_SETTING_KEY_REMOVE_MISSING_FILES, true));

        this->pathActions = std::make_shared<ShortcutsWindow>();
        this->pathActions->SetAlignment(text::AlignLeft);
        this->pathActions->AddShortcut(addKey, _TSTR("smart_add"));
        this->pathActions->AddShortcut(removeKey, _TSTR("smart_remove"));
        this->pathActions->SetChangedCallback([this](const std::string& key) {
            if (key == addKey) {
                this->AddSelectedDirectory();
            }
            else if (key == removeKey) {
                this->RemoveSelectedDirectory();
            }
        });
        this->AddWindow(this->pathActions);
    }

    if (DaemonAvailable()) {
        this->viaDaemon = checkbox("settings_library_type_local_via_daemon", daemon);
    }
    this->buttons = std::make_shared<ShortcutsWindow>();
    this->buttons->SetAlignment(text::AlignRight);
    this->buttons->AddShortcut(cancelKey, _TSTR("button_cancel"));
    this->buttons->AddShortcut(saveKey, _TSTR("button_save"));
    this->buttons->SetChangedCallback([this](const std::string& key) {
        this->KeyPress(key);
    });
    this->AddWindow(this->buttons);
}

void LocalLibrarySettingsLayout::Layout() {
    const int buttonsWidth = bounded_int(ShortcutsWindow::ShortcutWidth(cancelKey, _TSTR("button_cancel")) +
        ShortcutsWindow::ShortcutWidth(saveKey, _TSTR("button_save")));
    const int actionsWidth = this->pathActions
        ? bounded_int(ShortcutsWindow::ShortcutWidth(addKey, _TSTR("smart_add")) +
              ShortcutsWindow::ShortcutWidth(removeKey, _TSTR("smart_remove")))
        : 0;
    const int browseWidth = this->browseList ? bounded_int(u8cols(this->browseList->GetFrameTitle())) + 6 : 0;
    const int pathsWidth = this->pathsList ? bounded_int(u8cols(this->pathsList->GetFrameTitle())) + 6 : 0;
    int labelWidth = this->daemonNote ? bounded_int(this->daemonNote->Length()) : 0;
    for (const auto& control : { this->dotfiles, this->sync, this->removeMissing, this->viaDaemon }) {
        if (control) {
            labelWidth = std::max(labelWidth, bounded_int(control->Length()));
        }
    }

    /* use the outer margins for longer translations on narrow screens. */
    const int minimum = std::max({ buttonsWidth, actionsWidth, browseWidth + pathsWidth, labelWidth,
        bounded_int(u8cols(this->GetFrameTitle())) + 4 });
    const int margin = minimum + 4 <= Screen::GetWidth() ? 1 : 0;
    const int width = Screen::GetWidth() - 2 * margin;
    const int height = this->daemonNote ? 6 : std::min(Screen::GetHeight(), 17);
    this->MoveAndResize(margin, (Screen::GetHeight() - height) / 2, width, height);

    const int cx = this->GetContentWidth();
    const int inset = labelWidth + 2 <= cx ? 1 : 0;
    if (this->daemonNote) {
        this->viaDaemon->MoveAndResize(inset, 0, cx - 2 * inset, 1);
        this->daemonNote->MoveAndResize(inset, 1, cx - 2 * inset, 1);
        this->buttons->MoveAndResize(0, 3, cx, 1);
        return;
    }

    const bool wrap = actionsWidth + buttonsWidth > cx;
    const int listHeight = this->GetContentHeight() - (this->viaDaemon ? 4 : 3) - 1 - (wrap ? 2 : 1);
    const int split = std::clamp(std::max(browseWidth, cx * 2 / 5), 1, std::max(1, cx - pathsWidth));
    this->browseList->MoveAndResize(0, 0, split, listHeight);
    this->pathsList->MoveAndResize(split, 0, cx - split, listHeight);
    int y = listHeight;
    for (const auto& control : { this->dotfiles, this->sync, this->removeMissing, this->viaDaemon }) {
        if (control) {
            control->MoveAndResize(inset, y++, cx - 2 * inset, 1);
        }
    }
    ++y;
    this->pathActions->MoveAndResize(0, y, wrap ? cx : actionsWidth, 1);
    const int x = wrap ? 0 : actionsWidth;
    this->buttons->MoveAndResize(x, y + (wrap ? 1 : 0), cx - x, 1);
}

void LocalLibrarySettingsLayout::OnDotfilesChanged(Checkbox*, bool checked) {
    this->browseAdapter->SetDotfilesVisible(checked);
    this->browseList->OnAdapterChanged();
}

void LocalLibrarySettingsLayout::OnDirectoryActivated(ListWindow* list, size_t) {
    const auto index = this->browseAdapter->Select(list);
    if (index == DirectoryAdapter::NO_INDEX || !list->SetSelectedIndex(index)) {
        list->ScrollToTop();
    }
    else {
        list->ScrollTo(index);
    }
}

void LocalLibrarySettingsLayout::AddSelectedDirectory() {
    const auto index = this->browseList->GetSelectedIndex();
    if (index == ListWindow::NO_SELECTION) {
        return;
    }
    const auto path = this->browseAdapter->GetFullPathAt(index);
    if (!path.empty() && std::ranges::find(this->paths, path) == this->paths.end()) {
        this->paths.push_back(path);
        this->RefreshPaths();
        this->pathsList->ScrollToBottom();
    }
}

void LocalLibrarySettingsLayout::RemoveSelectedDirectory() {
    const auto index = this->pathsList->GetSelectedIndex();
    if (index < this->paths.size()) {
        this->paths.erase(this->paths.begin() + index);
        this->RefreshPaths();
    }
}

void LocalLibrarySettingsLayout::RefreshPaths() {
    this->pathsAdapter->Clear();
    for (const auto& path : this->paths) {
        this->pathsAdapter->AddEntry(path);
    }
    this->pathsList->OnAdapterChanged();
}

bool LocalLibrarySettingsLayout::Save() {
    api::Settings prefs(MC_SETTINGS_APPLICATION);
    prefs.Write({
        api::Setting(showDotfilesKey, this->dotfiles->IsChecked()),
        api::Setting(MC_SETTING_KEY_SYNC_ON_STARTUP, this->sync->IsChecked()),
        api::Setting(MC_SETTING_KEY_REMOVE_MISSING_FILES, this->removeMissing->IsChecked()),
    });
    if (prefs.Save() != MC_OK) {
        return false;
    }

    /* stage all path edits until save, then schedule one scan for the batch. */
    const auto current = this->indexer.Paths();
    bool changed = false;
    for (const auto& path : this->paths) {
        if (std::ranges::find(current, path) == current.end()) {
            if (this->indexer.AddPath(path) != MC_OK) {
                return false;
            }
            changed = true;
        }
    }
    for (const auto& path : current) {
        if (std::ranges::find(this->paths, path) == this->paths.end()) {
            if (this->indexer.RemovePath(path) != MC_OK) {
                return false;
            }
            changed = true;
        }
    }
    return !changed || this->indexer.Schedule(MC_INDEXER_SCAN_LOCAL) == MC_OK;
}

bool LocalLibrarySettingsLayout::KeyPress(const std::string& key) {
    if (key == "^[" || key == cancelKey) {
        this->Dismiss();
        return true;
    }
    if (key == saveKey) {
        const bool daemon = this->viaDaemon && this->viaDaemon->IsChecked();
        const bool wasDaemon = this->daemonNote != nullptr;
        if (!wasDaemon && !this->Save()) {
            windowutil::ShowMessage(_TSTR("settings_library_save_failed"));
            return true;
        }
        auto handoff = std::move(this->setDaemon);
        this->Dismiss();
        if (daemon != wasDaemon) {
            handoff(daemon);
        }
        return true;
    }
    if (this->browseList && key == " " && this->GetFocus() == this->browseList) {
        this->AddSelectedDirectory();
        return true;
    }
    if (this->pathsList && (key == "KEY_BACKSPACE" || key == removeKey) && this->GetFocus() == this->pathsList) {
        this->RemoveSelectedDirectory();
        return true;
    }
    return OverlayBase::KeyPress(key);
}
