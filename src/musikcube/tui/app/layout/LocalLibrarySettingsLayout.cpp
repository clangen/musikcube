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
#include <app/util/Messages.h>
#include <cursespp/App.h>
#include <cursespp/DialogOverlay.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/Screen.h>
#include <shared/SettingKeys.h>
#include <algorithm>
#include <utility>

namespace setting = musik::appprefs::keys;
using namespace musik::core;
using namespace musik::cube;
using namespace cursespp;

namespace {
    constexpr auto saveKey = "M-s";
    constexpr auto cancelKey = "ESC";
    constexpr auto addLibraryKey = "a";
    constexpr auto editLibraryKey = "e";
    constexpr auto removeLibraryKey = "r";
    constexpr auto selectLibraryKey = "l";
    constexpr auto addKey = "SPACE";
    constexpr auto removeKey = "KEY_DC";

    Color highlight(ScrollableWindow* window, size_t index, size_t, IScrollAdapter::EntryPtr) {
        if (window->GetScrollPosition().logicalIndex != index) {
            return Color::Default;
        }
        return window->IsFocused() ? Color::ListItemHighlighted : Color::ListItemHighlightedUnfocused;
    }

    class LocalLibraryEditor final : public OverlayBase {
    public:
        using Apply = std::function<bool(std::string, bool)>;

        LocalLibraryEditor(const std::string& title, bool primary, bool visible, Apply apply)
        : apply(std::move(apply)) {
            this->SetFrameTitle(primary ? _TSTR("settings_local_default") : _TSTR("settings_configure_local_library"));
            if (!primary) {
                this->label = std::make_shared<TextLabel>(_TSTR("settings_library_name"));
                this->name = std::make_shared<TextInput>(TextInput::StyleLine);
                style(*this->label);
                style(*this->name);
                this->name->SetEnterEnabled(false);
                this->name->SetText(title);
                this->name->SetFocusOrder(0);
                this->AddWindow(this->label);
                this->AddWindow(this->name);
            }
            style(*this->showTab);
            this->showTab->SetText(_TSTR("settings_library_show_tab"));
            this->showTab->SetChecked(visible);
            this->showTab->SetFocusOrder(1);
            this->AddWindow(this->showTab);
            this->buttons->SetAlignment(text::AlignRight);
            this->buttons->AddShortcut(cancelKey, _TSTR("button_cancel"));
            this->buttons->AddShortcut(saveKey, _TSTR("button_ok"));
            this->buttons->SetChangedCallback([this](const auto& key) {
                this->KeyPress(key);
            });
            this->AddWindow(this->buttons);
        }

        void Layout() override {
            const int labelWidth = this->label ? bounded_int(this->label->Length()) : 0;
            const int width = std::max({ 40, labelWidth + 25, bounded_int(this->showTab->Length()) + 4,
                bounded_int(u8cols(this->GetFrameTitle())) + 6,
                bounded_int(ShortcutsWindow::ShortcutWidth(cancelKey, _TSTR("button_cancel")) +
                    ShortcutsWindow::ShortcutWidth(saveKey, _TSTR("button_ok"))) + 4 });
            const int w = std::min(width, Screen::GetWidth());
            const int h = this->name ? 6 : 5;
            this->MoveAndResize((Screen::GetWidth() - w) / 2, (Screen::GetHeight() - h) / 2, w, h);
            const int cx = this->GetContentWidth();
            if (this->name) {
                const int label = std::min(labelWidth, cx - 11);
                this->label->MoveAndResize(1, 0, label, 1);
                this->name->MoveAndResize(label + 2, 0, cx - label - 3, 1);
            }
            this->showTab->MoveAndResize(1, this->name ? 1 : 0, cx - 2, 1);
            this->buttons->MoveAndResize(0, h - 3, cx, 1);
        }

        bool KeyPress(const std::string& key) override {
            if (key == "^[" || key == cancelKey) {
                this->Dismiss();
                return true;
            }
            if (key == saveKey || key == "KEY_ENTER") {
                if (this->apply(this->name ? this->name->GetText() : "", this->showTab->IsChecked())) {
                    this->Dismiss();
                }
                return true;
            }
            return OverlayBase::KeyPress(key);
        }

    private:
        Apply apply;
        std::shared_ptr<TextLabel> label;
        std::shared_ptr<TextInput> name;
        std::shared_ptr<Checkbox> showTab = std::make_shared<Checkbox>();
        std::shared_ptr<ShortcutsWindow> buttons = std::make_shared<ShortcutsWindow>();
    };
}

void LocalLibrarySettingsLayout::Show(
    LibraryConnections& connections, bool daemon, BeforeLibraryChange beforeLibraryChange)
{
    auto layout = std::shared_ptr<LocalLibrarySettingsLayout>(
        new LocalLibrarySettingsLayout(connections, daemon, std::move(beforeLibraryChange)));
    App::Overlays().Push(layout);
    layout->Select(connections.IsLocal(connections.Active()) ? connections.Active() : DefaultLocalLibrary);
}

LocalLibrarySettingsLayout::LocalLibrarySettingsLayout(
    LibraryConnections& connections, bool daemon, BeforeLibraryChange beforeLibraryChange)
: connections(connections)
, draft(connections.EditLibraries())
, daemon(daemon)
, beforeLibraryChange(std::move(beforeLibraryChange))
{
    this->SetFrameTitle(_TSTR("settings_configure_local_libraries"));
    this->selector = std::make_shared<TextLabel>();
    style(*this->selector);
    this->selector->Activated.connect(this, &LocalLibrarySettingsLayout::OnSelectorActivated);
    this->actions = std::make_shared<ShortcutsWindow>();
    this->actions->SetAlignment(text::AlignRight);
    this->actions->SetChangedCallback([this](const auto& key) { this->KeyPress(key); });
    this->AddWindow(this->actions);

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

    this->notice = std::make_shared<TextLabel>();
    style(*this->notice);
    this->AddWindow(this->notice);

    const api::Settings prefs(MC_SETTINGS_APPLICATION);
    this->browseAdapter = std::make_shared<DirectoryAdapter>();
    this->browseAdapter->SetAllowEscapeRoot(false);
    const bool showDotfiles = prefs.GetBool(setting::ShowDotfiles);
    this->browseAdapter->SetDotfilesVisible(showDotfiles);
    this->browseAdapter->SetItemDecorator(highlight);
    this->browseList = std::make_shared<ListWindow>(this->browseAdapter);
    this->browseList->SetFrameTitle(_TSTR("shortcuts_browse"));
    this->browseList->EntryActivated.connect(this, &LocalLibrarySettingsLayout::OnDirectoryActivated);
    this->pathsAdapter = std::make_shared<SimpleScrollAdapter>();
    this->pathsAdapter->SetItemDecorator(highlight);
    this->pathsList = std::make_shared<ListWindow>(this->pathsAdapter);
    this->pathsList->SetFrameTitle(_TSTR("settings_library_paths"));
    for (const auto& list : { this->browseList, this->pathsList }) {
        style(*list, true);
        list->SetFocusOrder(order++);
        this->AddWindow(list);
    }

    this->dotfiles = checkbox("settings_show_dotfiles", showDotfiles);
    this->dotfiles->CheckChanged.connect(this, &LocalLibrarySettingsLayout::OnDotfilesChanged);
    if (!daemon) {
        this->sync = checkbox("settings_sync_on_startup", prefs.GetBool(setting::SyncOnStartup, true));
        this->removeMissing =
            checkbox("settings_remove_missing", prefs.GetBool(setting::RemoveMissingFiles, true));
    }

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

    if (DaemonAvailable()) {
        this->viaDaemon = checkbox("settings_library_type_local_via_daemon", daemon);
    }
    this->selector->SetFocusOrder(order);
    this->AddWindow(this->selector);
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
    const int actionsWidth = bounded_int(ShortcutsWindow::ShortcutWidth(addKey, _TSTR("smart_add")) +
        ShortcutsWindow::ShortcutWidth(removeKey, _TSTR("smart_remove")));
    const int browseWidth = bounded_int(u8cols(this->browseList->GetFrameTitle())) + 6;
    const int pathsWidth = bounded_int(u8cols(this->pathsList->GetFrameTitle())) + 6;
    const bool primary = this->id == DefaultLocalLibrary;
    const bool managed = primary && this->daemon;
    const int commands = bounded_int(ShortcutsWindow::ShortcutWidth(addLibraryKey, _TSTR("settings_library_add")) +
        ShortcutsWindow::ShortcutWidth(editLibraryKey, _TSTR("settings_library_edit")) +
        (primary ? 0 : ShortcutsWindow::ShortcutWidth(removeLibraryKey, _TSTR("settings_library_remove"))));
    const bool unavailable = !this->paths.contains(this->id);
    int labelWidth = managed ? bounded_int(this->notice->Length()) : 0;
    for (const auto& control : { this->dotfiles, this->sync, this->removeMissing, this->viaDaemon }) {
        if (control) {
            labelWidth = std::max(labelWidth, bounded_int(control->Length()));
        }
    }

    /* use the outer margins for longer translations on narrow screens. */
    const int selectorWidth = bounded_int(this->selector->Length());
    const int daemonWidth = this->viaDaemon ? bounded_int(this->viaDaemon->Length()) + 2 : 0;
    const int minimum = std::max({ buttonsWidth + daemonWidth, actionsWidth, commands, browseWidth + pathsWidth,
        labelWidth, selectorWidth + 1, bounded_int(u8cols(this->GetFrameTitle())) + 4 });
    const int margin = minimum + 4 <= Screen::GetWidth() ? 1 : 0;
    const int width = Screen::GetWidth() - 2 * margin;
    const int height = std::min(Screen::GetHeight(), unavailable ? 8 : 18);
    this->MoveAndResize(margin, (Screen::GetHeight() - height) / 2, width, height);

    const int cx = this->GetContentWidth();
    const int inset = labelWidth + 2 <= cx && selectorWidth < cx ? 1 : 0;
    const bool wrap = actionsWidth + buttonsWidth > cx;
    const int options = primary ? (this->viaDaemon ? 4 : 3) : 1;
    const bool compact = !unavailable && this->GetContentHeight() < 5 + options + (wrap ? 2 : 1);
    /* keep at least one visible directory row when both command bars wrap. */
    const bool shareFooter = primary && compact && daemonWidth && daemonWidth + buttonsWidth <= cx;
    const bool stack = commands + selectorWidth + inset > cx && (!compact || shareFooter);
    const int top = stack ? 2 : 1;
    this->selector->MoveAndResize(inset, 0, cx - inset - (stack ? 0 : commands), 1);
    this->actions->MoveAndResize(stack ? 0 : cx - commands, top - 1, stack ? cx : commands, 1);
    if (unavailable) {
        if (managed) {
            this->viaDaemon->MoveAndResize(inset, top, cx - 2 * inset, 1);
        }
        this->notice->MoveAndResize(inset, top + 1, cx - 2 * inset, 1);
        this->buttons->MoveAndResize(0, this->GetContentHeight() - 1, cx, 1);
        return;
    }
    const int available = this->GetContentHeight() - top - options - (wrap ? 2 : 1) + (shareFooter ? 1 : 0);
    const int listHeight = std::max(3, available - (available > 3 ? 1 : 0));
    const int split = std::clamp(std::max(browseWidth, cx * 2 / 5), 1, std::max(1, cx - pathsWidth));
    this->browseList->MoveAndResize(0, top, split, listHeight);
    this->pathsList->MoveAndResize(split, top, cx - split, listHeight);
    int y = top + listHeight;
    for (const auto& control : { this->dotfiles, this->sync, this->removeMissing, this->viaDaemon }) {
        if (shareFooter && control == this->viaDaemon) {
            control->MoveAndResize(1, this->GetContentHeight() - 1, daemonWidth - 1, 1);
        }
        else if (control && (primary || control == this->dotfiles)) {
            control->MoveAndResize(inset, y++, cx - 2 * inset, 1);
        }
    }
    y = this->GetContentHeight() - (wrap ? 2 : 1);
    this->pathActions->MoveAndResize(0, y, wrap ? cx : actionsWidth, 1);
    const int x = shareFooter ? daemonWidth : (wrap ? 0 : actionsWidth);
    this->buttons->MoveAndResize(x, y + (wrap ? 1 : 0), cx - x, 1);
}

void LocalLibrarySettingsLayout::OnSelectorActivated(TextLabel*) {
    auto rows = std::make_shared<SimpleScrollAdapter>();
    rows->SetSelectable(true);
    rows->AddEntry(_TSTR("settings_local_default"));
    size_t selected = 0;
    size_t width = u8cols(_TSTR("settings_local_default"));
    for (const auto& local : this->draft.locals) {
        if (local.id == this->id) {
            selected = rows->GetEntryCount();
        }
        rows->AddEntry(local.name);
        width = std::max(width, u8cols(local.name));
    }
    auto list = std::make_shared<ListOverlay>();
    list->SetAdapter(rows)
        .SetTitle(this->GetFrameTitle())
        .SetWidth(std::min(Screen::GetWidth(), bounded_int(std::max(width, u8cols(this->GetFrameTitle()))) + 6))
        .SetSelectedIndex(selected)
        .SetItemSelectedCallback([this](ListOverlay*, IScrollAdapterPtr, size_t index) {
            if (index <= this->draft.locals.size()) {
                this->Select(index ? this->draft.locals[index - 1].id : DefaultLocalLibrary);
            }
        });
    App::Overlays().Push(list);
}

void LocalLibrarySettingsLayout::Select(LibraryId id) {
    const bool primary = id == DefaultLocalLibrary;
    const bool managed = primary && this->daemon;
    const auto row = std::ranges::find(this->draft.locals, id, &SavedLocalLibrary::id);
    const auto title = primary ? _TSTR("settings_local_default") : row->name;
    if (!managed && !this->paths.contains(id)) {
        try {
            this->paths.emplace(id, this->connections.LocalPaths(id));
        }
        catch (const api::Error&) {
            /* keep the row editable even when its database is offline. */
            this->notice->SetText(u8fmt(_TSTR("settings_local_open_failed"), title.c_str()));
        }
    }
    if (managed) {
        this->notice->SetText(_TSTR("settings_library_daemon_paths"));
    }
    const bool available = this->paths.contains(id);
    this->id = id;
    this->selector->SetText("> " + title + " [" + selectLibraryKey + "]");
    this->actions->RemoveAll();
    this->actions->AddShortcut(addLibraryKey, _TSTR("settings_library_add"));
    this->actions->AddShortcut(editLibraryKey, _TSTR("settings_library_edit"));
    if (!primary) {
        this->actions->AddShortcut(removeLibraryKey, _TSTR("settings_library_remove"));
    }

    const auto show = [](const auto& control, bool visible) {
        if (control) {
            if (visible) {
                control->Show();
            }
            else {
                control->Hide();
            }
        }
    };
    show(this->browseList, available);
    show(this->pathsList, available);
    show(this->pathActions, available);
    show(this->dotfiles, available);
    show(this->notice, !available);
    show(this->viaDaemon, primary);
    show(this->sync, primary && available);
    show(this->removeMissing, primary && available);
    this->IndexFocusables();
    if (available) {
        this->RefreshPaths();
        this->SetFocus(this->browseList);
    }
    else if (managed) {
        this->SetFocus(this->viaDaemon);
    }
    else {
        this->SetFocus(this->selector);
    }
    this->Layout();
    this->Redraw();
}

void LocalLibrarySettingsLayout::Edit(bool adding) {
    const bool primary = !adding && this->id == DefaultLocalLibrary;
    const auto row = std::ranges::find(this->draft.locals, this->id, &SavedLocalLibrary::id);
    const bool visible = adding || this->draft.IsOpen(this->id);
    App::Overlays().Push(std::make_shared<LocalLibraryEditor>(
        primary || adding ? "" : row->name, primary, visible, [this, adding](std::string name, bool showTab) {
            return this->ApplyEdit(adding, std::move(name), showTab);
        }));
}

bool LocalLibrarySettingsLayout::ApplyEdit(bool adding, std::string name, bool visible) {
    if (!adding && this->id == DefaultLocalLibrary) {
        if (!visible && (this->daemon || (this->viaDaemon && this->viaDaemon->IsChecked()))) {
            windowutil::ShowMessage(_TSTR("settings_local_stop_daemon"));
            return false;
        }
        if (!visible && this->draft.IsOpen(this->id) && this->draft.order.size() == 1) {
            windowutil::ShowMessage(_TSTR("settings_local_last_tab"));
            return false;
        }
        this->draft.SetOpen(this->id, visible);
        return true;
    }

    const auto first = name.find_first_not_of(" \t\r\n");
    if (first != std::string::npos) {
        name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
    }
    if (first == std::string::npos || name == _TSTR("settings_library_type_local") ||
        name == _TSTR("settings_local_default") ||
        this->draft.TitleInUse(name, adding ? DefaultLocalLibrary : this->id))
    {
        windowutil::ShowMessage(_TSTR("settings_local_name_invalid"));
        return false;
    }

    LibraryId edited = this->id;
    if (adding) {
        try {
            this->draft.locals.push_back(this->draft.NewLocal(std::move(name)));
        }
        catch (const api::Error&) {
            windowutil::ShowMessage(_TSTR("settings_library_save_failed"));
            return false;
        }
        edited = this->draft.locals.back().id;
        this->paths.try_emplace(edited);
    }
    else {
        auto local = std::ranges::find(this->draft.locals, edited, &SavedLocalLibrary::id);
        local->name = std::move(name);
    }

    this->draft.SetOpen(edited, visible);
    this->Select(edited);
    return true;
}

void LocalLibrarySettingsLayout::Remove() {
    auto dialog = std::make_shared<DialogOverlay>();
    dialog->SetTitle(this->GetFrameTitle())
        .SetMessage(_TSTR("settings_local_confirm_remove"))
        .AddButton("^[", "ESC", _TSTR("button_cancel"))
        .AddButton("KEY_ENTER", "ENTER", _TSTR("button_yes"), [this](std::string) {
            this->draft.SetOpen(this->id, false);
            this->paths.erase(this->id);
            std::erase_if(this->draft.locals, [this](const auto& local) { return local.id == this->id; });
            this->Select(DefaultLocalLibrary);
        });
    App::Overlays().Push(dialog);
}

void LocalLibrarySettingsLayout::Save() {
    const bool useDaemon = this->viaDaemon && this->viaDaemon->IsChecked();
    if (useDaemon != this->daemon || !this->draft.IsOpen(this->connections.Active())) {
        this->beforeLibraryChange([this, weak = this->weak_from_this()] {
            if (auto owner = weak.lock()) {
                this->Apply();
            }
        });
    }
    else {
        this->Apply();
    }
}

void LocalLibrarySettingsLayout::Apply() {
    const bool useDaemon = this->viaDaemon && this->viaDaemon->IsChecked();
    if (useDaemon) {
        this->draft.SetOpen(DefaultLocalLibrary, true);
    }
    if (this->connections.SaveLocalLibraries(this->draft, this->paths) != MC_OK) {
        windowutil::ShowMessage(_TSTR("settings_library_save_failed"));
        return;
    }
    if (this->SavePreferences() != MC_OK) {
        windowutil::ShowMessage(_TSTR("settings_local_preferences_failed"));
        return;
    }
    if (useDaemon != this->daemon) {
        this->Broadcast(message::SetDaemonMode, useDaemon);
    }
    this->Dismiss();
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
    auto& paths = this->paths.at(this->id);
    if (!path.empty() && std::ranges::find(paths, path) == paths.end()) {
        paths.push_back(path);
        this->RefreshPaths();
        this->pathsList->ScrollToBottom();
    }
}

void LocalLibrarySettingsLayout::RemoveSelectedDirectory() {
    const auto index = this->pathsList->GetSelectedIndex();
    auto& paths = this->paths.at(this->id);
    if (index < paths.size()) {
        paths.erase(paths.begin() + index);
        this->RefreshPaths();
    }
}

void LocalLibrarySettingsLayout::RefreshPaths() {
    this->pathsAdapter->Clear();
    for (const auto& path : this->paths.at(this->id)) {
        this->pathsAdapter->AddEntry(path);
    }
    this->pathsList->OnAdapterChanged();
}

mc_result LocalLibrarySettingsLayout::SavePreferences() {
    try {
        api::Settings prefs(MC_SETTINGS_APPLICATION);
        const bool dotfiles = this->dotfiles->IsChecked();
        if (this->sync) {
            prefs.Write({
                api::Setting(setting::ShowDotfiles, dotfiles),
                api::Setting(setting::SyncOnStartup, this->sync->IsChecked()),
                api::Setting(setting::RemoveMissingFiles, this->removeMissing->IsChecked()),
            });
        }
        else if (prefs.GetBool(setting::ShowDotfiles) != dotfiles) {
            prefs.SetBool(setting::ShowDotfiles, dotfiles);
        }
        else {
            return MC_OK;
        }
        return prefs.Save();
    }
    catch (const api::Error& error) {
        return error.Result();
    }
}

bool LocalLibrarySettingsLayout::KeyPress(const std::string& key) {
    if (key == "^[" || key == cancelKey) {
        this->Dismiss();
        return true;
    }
    if (key == addLibraryKey || key == editLibraryKey) {
        this->Edit(key == addLibraryKey);
        return true;
    }
    if (key == removeLibraryKey && this->id != DefaultLocalLibrary) {
        this->Remove();
        return true;
    }
    if (key == selectLibraryKey) {
        this->OnSelectorActivated(nullptr);
        return true;
    }
    if (key == saveKey) {
        this->Save();
        return true;
    }
    if (key == " " && this->GetFocus() == this->browseList) {
        this->AddSelectedDirectory();
        return true;
    }
    if ((key == "KEY_BACKSPACE" || key == removeKey) && this->GetFocus() == this->pathsList) {
        this->RemoveSelectedDirectory();
        return true;
    }
    return OverlayBase::KeyPress(key);
}
