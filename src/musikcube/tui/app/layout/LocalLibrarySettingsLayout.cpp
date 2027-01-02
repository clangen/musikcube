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
    constexpr auto openLibraryKey = "o";
    constexpr auto renameKey = "e";
    constexpr auto removeLibraryKey = "r";
    constexpr auto chooseLibraryKey = "c";
    constexpr auto addKey = "SPACE";
    constexpr auto removeKey = "KEY_DC";
    /* the browser frame occupies the outermost column on either side. */
    constexpr int horizontalMargin = 2;

    Color highlight(ScrollableWindow* window, size_t index, size_t, IScrollAdapter::EntryPtr) {
        if (window->GetScrollPosition().logicalIndex != index) {
            return Color::Default;
        }
        return window->IsFocused() ? Color::ListItemHighlighted : Color::ListItemHighlightedUnfocused;
    }

    class LibraryNameEditor final : public OverlayBase {
    public:
        using Apply = std::function<bool(std::string)>;

        LibraryNameEditor(const std::string& title, const std::string& name, Apply apply)
        : apply(std::move(apply)) {
            this->SetFrameTitle(title);
            this->label = std::make_shared<TextLabel>(_TSTR("settings_library_name"));
            this->name = std::make_shared<TextInput>(TextInput::StyleLine);
            style(*this->label);
            style(*this->name);
            this->name->SetEnterEnabled(false);
            this->name->SetText(name);
            this->name->SetFocusOrder(0);
            this->AddWindow(this->label);
            this->AddWindow(this->name);
            this->buttons->SetAlignment(text::AlignRight);
            this->buttons->AddShortcut(cancelKey, _TSTR("button_cancel"));
            this->buttons->AddShortcut(saveKey, _TSTR("button_ok"));
            this->buttons->SetChangedCallback([this](const auto& key) {
                this->KeyPress(key);
            });
            this->AddWindow(this->buttons);
        }

        void Layout() override {
            const int labelWidth = bounded_int(this->label->Length());
            const int width = std::max({ 40, labelWidth + 25, bounded_int(u8cols(this->GetFrameTitle())) + 6,
                bounded_int(ShortcutsWindow::ShortcutWidth(cancelKey, _TSTR("button_cancel")) +
                    ShortcutsWindow::ShortcutWidth(saveKey, _TSTR("button_ok"))) +
                    4 });
            const int w = std::min(width, Screen::GetWidth() - 2 * horizontalMargin);
            constexpr int h = 5;
            this->MoveAndResize((Screen::GetWidth() - w) / 2, (Screen::GetHeight() - h) / 2, w, h);
            const int cx = this->GetContentWidth();
            const int label = std::min(labelWidth, cx - 11);
            this->label->MoveAndResize(1, 0, label, 1);
            this->name->MoveAndResize(label + 2, 0, cx - label - 3, 1);
            this->buttons->MoveAndResize(0, h - 3, cx, 1);
        }

        bool KeyPress(const std::string& key) override {
            if (key == "^[" || key == cancelKey) {
                this->Dismiss();
                return true;
            }
            if (key == saveKey || key == "KEY_ENTER") {
                if (this->apply(this->name->GetText())) {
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
    this->choose = std::make_shared<ShortcutsWindow>();
    this->choose->AddShortcut(chooseLibraryKey, _TSTR("settings_local_choose"));
    this->actions = std::make_shared<ShortcutsWindow>();
    for (const auto& shortcuts : { this->choose, this->actions }) {
        shortcuts->SetAlignment(text::AlignRight);
        shortcuts->SetChangedCallback([this](const auto& key) {
            this->KeyPress(key);
        });
        this->AddWindow(shortcuts);
    }

    int order = 0;
    const auto checkbox = [this, &order](const char* label, bool checked = false) {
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
    this->showTab = checkbox("settings_library_show_tab");
    this->showTab->CheckChanged.connect(this, &LocalLibrarySettingsLayout::OnShowTabChanged);
    this->sync = checkbox("settings_sync_on_startup");
    this->removeMissing = checkbox("settings_remove_missing");
    this->sync->CheckChanged.connect(this, &LocalLibrarySettingsLayout::OnScanOptionsChanged);
    this->removeMissing->CheckChanged.connect(this, &LocalLibrarySettingsLayout::OnScanOptionsChanged);

    this->pathActions = std::make_shared<ShortcutsWindow>();
    this->pathActions->SetAlignment(text::AlignLeft);
    this->pathActions->AddShortcut(addKey, _TSTR("smart_add"));
    this->pathActions->AddShortcut(removeKey, _TSTR("smart_remove"));
    this->pathActions->AddShortcut(openLibraryKey, _TSTR("settings_local_open"));
    this->pathActions->SetChangedCallback([this](const std::string& key) {
        if (key == addKey) {
            this->AddSelectedDirectory();
        }
        else if (key == removeKey) {
            this->RemoveSelectedDirectory();
        }
        else if (key == openLibraryKey) {
            this->OpenSelectedDirectory();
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
        ShortcutsWindow::ShortcutWidth(removeKey, _TSTR("smart_remove")) +
        ShortcutsWindow::ShortcutWidth(openLibraryKey, _TSTR("settings_local_open")));
    const int browseWidth = bounded_int(u8cols(this->browseList->GetFrameTitle())) + 6;
    const int pathsWidth = bounded_int(u8cols(this->pathsList->GetFrameTitle())) + 6;
    const bool primary = this->id == DefaultLocalLibrary;
    const bool managed = primary && this->daemon;
    const int chooseWidth =
        bounded_int(ShortcutsWindow::ShortcutWidth(chooseLibraryKey, _TSTR("settings_local_choose")));
    int editWidth = bounded_int(ShortcutsWindow::ShortcutWidth(addLibraryKey, _TSTR("settings_library_add")));
    if (!primary) {
        editWidth += bounded_int(ShortcutsWindow::ShortcutWidth(renameKey, _TSTR("settings_local_rename")) +
            ShortcutsWindow::ShortcutWidth(removeLibraryKey, _TSTR("settings_library_remove")));
    }
    const int commands = chooseWidth + editWidth;
    const bool unavailable = !this->paths.contains(this->id);
    const auto controls = { unavailable ? nullptr : this->dotfiles, this->showTab, managed ? nullptr : this->sync,
        managed ? nullptr : this->removeMissing, primary ? this->viaDaemon : nullptr };
    int options = 0;
    int labelWidth = unavailable ? bounded_int(this->notice->Length()) : 0;
    for (const auto& control : controls) {
        if (control) {
            ++options;
            labelWidth = std::max(labelWidth, bounded_int(control->Length()));
        }
    }

    const int selectorWidth = bounded_int(this->selector->Length());
    const int daemonWidth = primary && this->viaDaemon ? bounded_int(this->viaDaemon->Length()) + 2 : 0;
    const int margin = labelWidth + 2 <= Screen::GetWidth() - 2 * horizontalMargin ? horizontalMargin : 1;
    const int width = Screen::GetWidth() - 2 * margin;
    const int height = std::min(Screen::GetHeight(), unavailable ? 7 + options : 18);
    this->MoveAndResize(margin, (Screen::GetHeight() - height) / 2, width, height);

    const int cx = this->GetContentWidth();
    const int inset = labelWidth + 2 <= cx && selectorWidth < cx ? 1 : 0;
    const bool wrap = !unavailable && actionsWidth + buttonsWidth > cx;
    const bool stack = commands + selectorWidth + inset > cx;
    const int top = stack ? 2 : 1;
    /* when the shortcuts need two rows, keep Choose beside the library name. */
    const bool splitCommands = commands > cx;
    const int chooseX = std::max(0, cx - (splitCommands ? chooseWidth : commands));
    const int nameEnd = stack && !splitCommands ? cx : chooseX;
    this->selector->MoveAndResize(inset, 0, std::max(1, nameEnd - inset), 1);
    this->choose->MoveAndResize(chooseX, splitCommands ? 0 : top - 1, std::min(cx, chooseWidth), 1);
    this->actions->MoveAndResize(std::max(0, cx - editWidth), top - 1, std::min(cx, editWidth), 1);
    const int footer = this->GetContentHeight() - (wrap ? 2 : 1);
    const int available = footer - top - options;
    /* keep a directory row when both command bars wrap. pair Show tab
    with another checkbox before moving the daemon option into the footer. */
    const bool pairOptions = !unavailable && available < 3;
    const bool shareFooter = pairOptions && daemonWidth && available < 2;
    int y = top;
    if (unavailable) {
        this->notice->MoveAndResize(inset, y++, cx - 2 * inset, 1);
    }
    else {
        const int listHeight = std::max(3, available - 1);
        const int split = std::clamp(std::max(browseWidth, cx * 2 / 5), 1, std::max(1, cx - pathsWidth));
        this->browseList->MoveAndResize(0, y, split, listHeight);
        this->pathsList->MoveAndResize(split, y, cx - split, listHeight);
        this->pathActions->MoveAndResize(0, footer, wrap ? cx : actionsWidth, 1);
        y += listHeight;
    }
    const int tabWidth = std::min(bounded_int(this->showTab->Length()), cx / 2);
    const int remaining = cx - 2 * inset - tabWidth - 2;
    const auto paired = bounded_int(this->sync->Length()) <= remaining ? this->sync : this->dotfiles;
    for (const auto& control : controls) {
        if (pairOptions && control == this->showTab) {
            continue;
        }
        if (pairOptions && control == paired) {
            const bool tabFirst = paired == this->sync;
            this->showTab->MoveAndResize(tabFirst ? inset : cx - inset - tabWidth, y, tabWidth, 1);
            control->MoveAndResize(tabFirst ? inset + tabWidth + 2 : inset, y++, remaining, 1);
        }
        else if (shareFooter && control == this->viaDaemon) {
            control->MoveAndResize(1, this->GetContentHeight() - 1, daemonWidth - 1, 1);
        }
        else if (control) {
            control->MoveAndResize(inset, y++, cx - 2 * inset, 1);
        }
    }
    const int x = shareFooter ? daemonWidth : (unavailable || wrap ? 0 : actionsWidth);
    this->buttons->MoveAndResize(x, this->GetContentHeight() - 1, cx - x, 1);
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
    if (managed) {
        this->notice->SetText(_TSTR("settings_library_daemon_paths"));
    }
    else if (!this->paths.contains(id) && !this->connections.IsLocal(id)) {
        this->notice->SetText(_TSTR("settings_local_open_pending"));
    }
    else if (!this->paths.contains(id)) {
        try {
            this->paths.emplace(id, this->connections.LocalPaths(id));
        }
        catch (const api::Error&) {
            /* keep the row editable even when its database is offline. */
            this->notice->SetText(u8fmt(_TSTR("settings_local_open_failed"), title.c_str()));
        }
    }
    const bool available = this->paths.contains(id);
    this->id = id;
    this->selector->SetText("> " + title);
    this->actions->RemoveAll();
    this->actions->AddShortcut(addLibraryKey, _TSTR("settings_library_add"));
    if (!primary) {
        this->actions->AddShortcut(renameKey, _TSTR("settings_local_rename"));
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
    show(this->sync, !managed);
    show(this->removeMissing, !managed);
    this->showTab->SetChecked(this->draft.IsOpen(id));
    const auto& options = primary ? this->draft.defaultLocal : row->options;
    this->sync->SetChecked(options.scan_on_startup);
    this->removeMissing->SetChecked(options.remove_missing_files);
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

void LocalLibrarySettingsLayout::EditName(std::optional<SavedLocalLibrary> addition) {
    const auto title = _TSTR(addition ? "settings_library_new" : "settings_local_rename_title");
    const auto name = addition ? "" : std::ranges::find(this->draft.locals, this->id, &SavedLocalLibrary::id)->name;
    App::Overlays().Push(std::make_shared<LibraryNameEditor>(
        title, name, [this, addition = std::move(addition)](std::string value) mutable {
            return this->ApplyName(addition, std::move(value));
        }));
}

bool LocalLibrarySettingsLayout::ApplyName(std::optional<SavedLocalLibrary>& addition, std::string name) {
    const auto first = name.find_first_not_of(" \t\r\n");
    if (first != std::string::npos) {
        name = name.substr(first, name.find_last_not_of(" \t\r\n") - first + 1);
    }
    if (first == std::string::npos || name == _TSTR("settings_library_type_local") ||
        name == _TSTR("settings_local_default") ||
        this->draft.TitleInUse(name, addition ? DefaultLocalLibrary : this->id))
    {
        windowutil::ShowMessage(_TSTR("settings_local_name_invalid"));
        return false;
    }

    LibraryId edited = this->id;
    if (addition) {
        edited = addition->id;
        addition->name = std::move(name);
        if (addition->IsNew()) {
            this->paths.try_emplace(edited);
        }
        this->draft.locals.push_back(std::move(*addition));
        this->draft.SetOpen(edited, true);
    }
    else {
        auto local = std::ranges::find(this->draft.locals, edited, &SavedLocalLibrary::id);
        local->name = std::move(name);
    }

    this->librariesEdited = true;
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
            this->librariesEdited = true;
            this->paths.erase(this->id);
            std::erase_if(this->draft.locals, [this](const auto& local) {
                return local.id == this->id;
            });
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
    /* turning off the daemon alone must work even if the tab list could not be read. */
    if (!this->daemon || useDaemon || this->librariesEdited) {
        const auto saved = this->connections.SaveLocalLibraries(this->draft, this->paths);
        if (saved.failedPaths) {
            const auto* local = this->connections.FindLocal(*saved.failedPaths);
            const auto name = local ? local->name : _TSTR("settings_local_default");
            if (saved.status == MC_ERROR_STALE_SNAPSHOT) {
                /* the indexer has refreshed these paths. a blind retry would
                overwrite the other editor's changes with our old draft. */
                this->paths.erase(*saved.failedPaths);
                this->Select(*saved.failedPaths);
                windowutil::ShowMessage(u8fmt(_TSTR("settings_library_paths_stale"), name.c_str()));
            }
            else {
                windowutil::ShowMessage(u8fmt(_TSTR("settings_library_paths_failed"), name.c_str()));
            }
            return;
        }
        if (saved.status != MC_OK) {
            windowutil::ShowMessage(_TSTR(
                saved.status == MC_ERROR_STALE_SNAPSHOT ? "settings_library_stale" : "settings_library_save_failed"));
            return;
        }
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

void LocalLibrarySettingsLayout::OnShowTabChanged(Checkbox* control, bool visible) {
    if (!visible && this->id == DefaultLocalLibrary) {
        const bool managed = this->daemon || (this->viaDaemon && this->viaDaemon->IsChecked());
        if (managed || this->draft.order.size() == 1) {
            control->SetChecked(true);
            windowutil::ShowMessage(_TSTR(managed ? "settings_local_stop_daemon" : "settings_local_last_tab"));
            return;
        }
    }
    this->draft.SetOpen(this->id, visible);
    this->librariesEdited = true;
}

void LocalLibrarySettingsLayout::OnScanOptionsChanged(Checkbox*, bool) {
    this->librariesEdited = true;
    const auto row = std::ranges::find(this->draft.locals, this->id, &SavedLocalLibrary::id);
    auto& options = this->id == DefaultLocalLibrary ? this->draft.defaultLocal : row->options;
    options.scan_on_startup = this->sync->IsChecked();
    options.remove_missing_files = this->removeMissing->IsChecked();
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

std::string LocalLibrarySettingsLayout::SelectedDirectory() const {
    const auto index = this->browseList->GetSelectedIndex();
    return index == ListWindow::NO_SELECTION ? std::string {} : this->browseAdapter->GetFullPathAt(index);
}

void LocalLibrarySettingsLayout::OpenSelectedDirectory() {
    const auto path = this->SelectedDirectory();
    if (path.empty()) {
        windowutil::ShowMessage(_TSTR("settings_local_missing"));
        return;
    }
    try {
        auto local = this->draft.ExistingLocal({}, path);
        auto dialog = std::make_shared<DialogOverlay>();
        dialog->SetMessage(_TSTR("settings_local_confirm_open") + "\n" + path)
            .AddButton("^[", "ESC", _TSTR("button_cancel"))
            .AddButton(
                "KEY_ENTER", "ENTER", _TSTR("button_continue"), [this, local = std::move(local)](std::string) mutable {
                    this->EditName(std::move(local));
                });
        App::Overlays().Push(dialog);
    }
    catch (const api::Error& error) {
        if (error.Result() == MC_ERROR_IO) {
            windowutil::ShowMessage(u8fmt(_TSTR("settings_local_open_failed"), path.c_str()));
        }
        else {
            windowutil::ShowMessage(error.Result() == MC_ERROR_NOT_FOUND ? _TSTR("settings_local_missing")
                                                                         : _TSTR("settings_local_duplicate"));
        }
    }
}

void LocalLibrarySettingsLayout::AddSelectedDirectory() {
    const auto path = this->SelectedDirectory();
    auto& paths = this->paths.at(this->id);
    if (!path.empty() && std::ranges::find(paths, path) == paths.end()) {
        this->librariesEdited = true;
        paths.push_back(path);
        this->RefreshPaths();
        this->pathsList->ScrollToBottom();
    }
}

void LocalLibrarySettingsLayout::RemoveSelectedDirectory() {
    const auto index = this->pathsList->GetSelectedIndex();
    auto& paths = this->paths.at(this->id);
    if (index < paths.size()) {
        this->librariesEdited = true;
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
        prefs.SetBool(setting::ShowDotfiles, this->dotfiles->IsChecked());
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
    if (key == addLibraryKey) {
        try {
            this->EditName(this->draft.NewLocal({}));
        }
        catch (const api::Error&) {
            windowutil::ShowMessage(_TSTR("settings_library_save_failed"));
        }
        return true;
    }
    if (key == renameKey && this->id != DefaultLocalLibrary) {
        this->EditName();
        return true;
    }
    if (key == removeLibraryKey && this->id != DefaultLocalLibrary) {
        this->Remove();
        return true;
    }
    if (key == chooseLibraryKey) {
        this->OnSelectorActivated(nullptr);
        return true;
    }
    if (key == saveKey) {
        this->Save();
        return true;
    }
    if (key == openLibraryKey && this->paths.contains(this->id)) {
        this->OpenSelectedDirectory();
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
