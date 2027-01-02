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
#include "RemoteLibrariesOverlay.h"

#include <app/util/Locale.h>
#include <app/util/Messages.h>
#include <app/util/WindowUtil.h>
#include <cursespp/App.h>
#include <cursespp/DialogOverlay.h>
#include <cursespp/Screen.h>
#include <musikcore/common/String.h>

#include <algorithm>
#include <utility>

using namespace musik::core::sdk;
using namespace musik::cube;
using namespace cursespp;

namespace {
    constexpr auto addKey = "a";
    constexpr auto editKey = "e";
    constexpr auto removeKey = "r";
    constexpr auto disconnectKey = "d";
    constexpr auto toggleKey = "SPACE";
    constexpr auto checked = "[x]";
    constexpr auto unchecked = "[ ]";
    constexpr auto saveKey = "M-s";
    constexpr int dialogHeight = 18;
    constexpr int formRows = 13;

    std::string trim(const std::string& text) {
        const auto first = text.find_first_not_of(" \t\r\n");
        return first == std::string::npos
            ? std::string()
            : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
    }
}

void RemoteLibrariesOverlay::Show(
    LibraryConnections& connections, LibraryId editId, BeforeLibraryChange beforeLibraryChange)
{
    auto overlay = std::shared_ptr<RemoteLibrariesOverlay>(
        new RemoteLibrariesOverlay(connections, std::move(beforeLibraryChange)));
    const auto& remotes = connections.Remotes();
    const auto id = editId == DefaultLocalLibrary ? connections.Active() : editId;
    const auto selected = std::ranges::find(remotes, id, &SavedRemoteLibrary::id);
    overlay->Refresh(selected == remotes.end() ? 0 : selected - remotes.begin());
    App::Overlays().Push(overlay);
    if (editId != DefaultLocalLibrary && selected != remotes.end()) {
        overlay->BeginEdit(false);
    }
}

RemoteLibrariesOverlay::RemoteLibrariesOverlay(LibraryConnections& connections, BeforeLibraryChange beforeLibraryChange)
: connections(connections)
, beforeLibraryChange(std::move(beforeLibraryChange))
, rows(std::make_shared<SimpleScrollAdapter>())
, list(std::make_shared<ListWindow>(this->rows))
, editor(std::make_shared<RemoteLibrarySettingsLayout>())
, message(std::make_shared<TextLabel>())
, shortcuts(std::make_shared<ShortcutsWindow>())
, extra(std::make_shared<ShortcutsWindow>()) {
    this->SetFrameTitle(_TSTR("settings_configure_remote_libraries"));
    style(*this->list);
    this->rows->SetItemDecorator([this](ScrollableWindow*, size_t index, size_t, auto) -> Color {
        if (index != this->list->GetSelectedIndex() || (this->connections.Remotes().empty() && !this->editingFrom)) {
            return Color::OverlayContent;
        }
        return this->editingFrom ? Color::ListItemHighlightedUnfocused : Color::ButtonHighlighted;
    });
    this->list->SetFocusOrder(0);
    this->editor->SetFocusOrder(1);
    this->AddWindow(this->list);
    this->AddWindow(this->editor);
    this->AddWindow(this->message);
    for (const auto& bar : { this->shortcuts, this->extra }) {
        bar->SetAlignment(text::AlignCenter);
        bar->SetChangedCallback([this](const std::string& key) {
            this->KeyPress(key);
        });
        this->AddWindow(bar);
    }
    this->list->SelectionChanged.connect(this, &RemoteLibrariesOverlay::OnSelectionChanged);
}

void RemoteLibrariesOverlay::Refresh(size_t index) {
    const auto& remotes = this->connections.Remotes();
    this->editingFrom.reset();
    this->rows->Clear();
    for (const auto& remote : remotes) {
        const auto mark = this->connections.TabVisible(remote.id) ? checked : unchecked;
        const auto title = remote.connectLocal
            ? u8fmt(_TSTR("library_tab_daemon"), remote.Title().c_str())
            : remote.Title();
        this->rows->AddEntry(std::string(mark) + " " + title);
    }
    if (remotes.empty()) {
        this->rows->AddEntry(_TSTR("settings_library_empty"));
    }
    index = std::min(index, this->rows->GetEntryCount() - 1);
    /* a rename or removal can replace the remote without changing the index. */
    if (this->list->GetSelectedIndex() == index) {
        this->Preview(index);
    }
    else {
        this->list->SetSelectedIndex(index);
    }
    this->list->OnAdapterChanged();
    this->SetFocus(this->list);
}

void RemoteLibrariesOverlay::OnSelectionChanged(ListWindow*, size_t index, size_t) {
    if (!this->editingFrom) {
        this->Preview(index);
    }
}

void RemoteLibrariesOverlay::Preview(size_t index) {
    const auto& remotes = this->connections.Remotes();
    if (index < remotes.size()) {
        this->editor->Load(remotes[index]);
    }
    this->Layout();
}

void RemoteLibrariesOverlay::Layout() {
    const bool empty = this->connections.Remotes().empty() && !this->editingFrom;
    const auto hint = u8fmt(_TSTR("settings_library_empty_hint"), addKey);
    const int formWidth = std::max(this->editor->MinimumWidth(), bounded_int(u8cols(hint)));
    const int listWidth = std::max({ 18, bounded_int(u8cols(_TSTR("settings_library_empty"))),
        bounded_int(u8cols(_TSTR("settings_library_new"))) + 1 });
    const auto status = std::max(u8cols(_TSTR("settings_library_unsaved")), u8cols(_TSTR("settings_library_editing")));
    const int minimum = std::max(formWidth + listWidth + 7, bounded_int(u8cols(this->GetFrameTitle()) + status) + 10);
    /* leave a cell between frames unless the form needs it to fit. */
    const int margin = Screen::GetWidth() >= minimum + 4 ? 2 : 1;
    const int width = std::min(Screen::GetWidth() - 2 * margin, std::max(96, minimum));
    const bool small = Screen::GetHeight() < dialogHeight || width < minimum;
    const int cy = small ? 3 : dialogHeight;
    this->MoveAndResize((Screen::GetWidth() - width) / 2, (Screen::GetHeight() - cy) / 2, width, cy);
    if (small) {
        this->list->Hide();
        this->editor->Hide();
        this->shortcuts->Hide();
        this->extra->Hide();
        this->message->SetText(_TSTR("terminal_too_small"), text::AlignCenter);
        this->message->SetContentColor(Color::TextError);
        this->message->MoveAndResize(0, 0, width - 2, 1);
        this->message->Show();
        this->IndexFocusables();
        return;
    }

    this->UpdateShortcuts(width - 2);
    const int top = this->extra->IsVisibleInParent() ? 0 : 1;
    const int left = std::clamp(std::min(27, width / 3 - 2), listWidth, width - formWidth - 7);
    this->list->MoveAndResize(1, top, left, formRows);
    this->list->Show();
    const auto index = this->list->GetSelectedIndex();
    if (index < this->rows->GetEntryCount() && !this->list->IsEntryVisible(index)) {
        this->list->ScrollTo(index);
    }
    if (empty) {
        this->editor->Hide();
        this->message->SetText(hint, text::AlignLeft);
        this->message->SetContentColor(Color::OverlayContent);
        this->message->MoveAndResize(left + 4, top, width - left - 7, 1);
        this->message->Show();
    }
    else {
        this->message->Hide();
        this->editor->MoveAndResize(left + 4, top, width - left - 7, formRows);
        this->editor->Show();
    }
    this->IndexFocusables();
    this->Redraw();
    if (this->IsVisible() && !this->GetFocus()) {
        this->FocusFirst();
    }
}

void RemoteLibrariesOverlay::OnRedraw() {
    this->Clear();
    this->DrawFrameAndTitle();
    if (this->editingFrom && this->GetHeight() == dialogHeight) {
        const auto status =
            " " + _TSTR(this->HasChanges() ? "settings_library_unsaved" : "settings_library_editing") + " ";
        const Color color = Color::ShortcutRowDefault;
        wattron(this->GetFrame(), color);
        mvwaddstr(this->GetFrame(), 0, this->GetWidth() - bounded_int(u8cols(status)) - 2, status.c_str());
        wattroff(this->GetFrame(), color);
    }
    if (this->list && this->list->IsVisible() && this->GetHeight() == dialogHeight) {
        auto* window = this->GetContent();
        const Color color = Color::OverlayFrame;
        wattron(window, color);
        mvwvline(window, this->list->GetY(), this->list->GetWidth() + 2, ACS_VLINE, formRows);
        wattroff(window, color);
    }
}

void RemoteLibrariesOverlay::UpdateShortcuts(int width) {
    this->shortcuts->RemoveAll();
    this->extra->RemoveAll();
    auto bar = this->shortcuts;
    int used = 0;
    const auto add = [&](const char* key, const char* label) {
        const auto caption = _TSTR(label);
        const int cells = bounded_int(ShortcutsWindow::ShortcutWidth(key, caption));
        if (used + cells > width) {
            bar = this->extra;
            used = 0;
        }
        bar->AddShortcut(key, caption);
        used += cells;
    };
    if (this->editingFrom) {
        add("ESC", "button_cancel");
        add(saveKey, "button_save");
    }
    else {
        add(addKey, "settings_library_add");
        const auto& remotes = this->connections.Remotes();
        const auto index = this->list->GetSelectedIndex();
        if (index < remotes.size()) {
            const auto id = remotes[index].id;
            add(editKey, "settings_library_edit");
            if (this->connections.IsOpen(id)) {
                add(disconnectKey, "settings_library_disconnect");
            }
            add(removeKey, "settings_library_remove");
            const bool visible = this->connections.TabVisible(id);
            add(toggleKey, visible ? "settings_library_hide_tab" : "settings_library_show_tab");
            if (visible) {
                const bool retry =
                    id == this->connections.Active() && !this->connections.Ready() && !this->connections.Connecting();
                add("ENTER", retry ? "button_retry" : "button_select");
            }
        }
        add("ESC", "button_close");
    }
    const int bottom = this->GetContentHeight() - 1;
    const bool wrap = bar == this->extra;
    this->shortcuts->MoveAndResize(0, bottom - (wrap ? 1 : 0), width, 1);
    this->shortcuts->Show();
    if (wrap) {
        this->extra->MoveAndResize(0, bottom, width, 1);
        this->extra->Show();
    }
    else {
        this->extra->Hide();
    }
}

void RemoteLibrariesOverlay::BeginEdit(bool add) {
    const auto& remotes = this->connections.Remotes();
    const auto index = this->list->GetSelectedIndex();
    if (!add && index >= remotes.size()) {
        return;
    }
    this->editingFrom = index;
    if (add) {
        if (remotes.empty()) {
            this->rows->Clear();
        }
        this->rows->AddEntry(" " + _TSTR("settings_library_new"));
        this->list->SetSelectedIndex(remotes.size());
        this->editor->Load({});
    }
    this->list->OnAdapterChanged();
    this->Layout();
    this->editor->FocusFirst();
    this->SetFocus(this->editor);
}

bool RemoteLibrariesOverlay::HasChanges() const {
    const auto& remotes = this->connections.Remotes();
    const auto index = this->list->GetSelectedIndex();
    return index >= remotes.size() || this->editor->Remote() != remotes[index];
}

void RemoteLibrariesOverlay::LeaveEditor(std::optional<size_t> next) {
    const auto discardTo = next.value_or(*this->editingFrom);
    if (!this->HasChanges()) {
        this->Refresh(discardTo);
        return;
    }
    auto dialog = std::make_shared<DialogOverlay>();
    dialog->SetTitle(_TSTR("settings_library_unsaved"))
        .SetMessage(_TSTR("settings_library_confirm_save"))
        .AddButton("^[", "ESC", _TSTR("button_keep_editing"))
        .AddButton("d", "d", _TSTR("button_discard"),
            [this, discardTo](std::string) {
                this->Refresh(discardTo);
            })
        .AddButton(saveKey, saveKey, _TSTR("button_save"), [this, next](std::string) {
            this->Save(next);
        });
    App::Overlays().Push(dialog);
}

void RemoteLibrariesOverlay::ApplyChange(bool closesLibrary, std::function<void()> change, const std::string& prompt) {
    /* confirm the server operation first. cancelling it should leave the playlist untouched. */
    auto apply = [this, closesLibrary, change = std::move(change)]() mutable {
        if (!closesLibrary) {
            change();
            return;
        }

        /* the user can close this dialog while the playlist save is in flight. */
        this->beforeLibraryChange([weak = this->weak_from_this(), change = std::move(change)] {
            if (auto overlay = weak.lock()) {
                change();
            }
        });
    };
    if (prompt.empty()) {
        apply();
        return;
    }

    auto dialog = std::make_shared<DialogOverlay>();
    dialog->SetTitle(_TSTR("settings_configure_remote_libraries"))
        .SetMessage(prompt)
        .AddButton("^[", "ESC", _TSTR("button_cancel"))
        .AddButton("KEY_ENTER", "ENTER", _TSTR("button_yes"), [apply = std::move(apply)](std::string) mutable {
            apply();
        });
    App::Overlays().Push(dialog);
}

void RemoteLibrariesOverlay::Save(std::optional<size_t> next) {
    auto remote = this->editor->Remote();
    remote.name = trim(remote.name);
    remote.host = trim(remote.host);
    const auto index = this->list->GetSelectedIndex();
    const bool visible = remote.id == DefaultLocalLibrary || this->connections.TabVisible(remote.id);
    this->SaveRemote(std::move(remote), visible, next.value_or(index));
}

void RemoteLibrariesOverlay::ToggleTab(size_t index) {
    const auto& remote = this->connections.Remotes()[index];
    this->SaveRemote(remote, !this->connections.TabVisible(remote.id), index);
}

void RemoteLibrariesOverlay::SaveRemote(SavedRemoteLibrary remote, bool visible, size_t selected) {
    const bool reopen = this->connections.WouldReopenLibrary(remote, visible);
    auto commit = [this, remote = std::move(remote), visible, selected] {
        const auto result = this->connections.Save(remote, visible);
        if (result == MC_OK) {
            this->Refresh(selected);
        }
        else if (result == MC_ERROR_STALE_SNAPSHOT) {
            windowutil::ShowMessage(_TSTR("settings_library_stale"));
        }
        else {
            windowutil::ShowMessage(_TSTR(
                result == MC_ERROR_INVALID_ARGUMENT ? "settings_library_invalid" : "settings_library_save_failed"));
        }
    };
    this->ApplyChange(reopen, std::move(commit));
}

IWindowPtr RemoteLibrariesOverlay::FocusFirst() {
    if (this->editingFrom && this->editor->IsVisible()) {
        this->SetFocus(this->editor);
        return this->GetFocus();
    }
    return OverlayBase::FocusFirst();
}

IWindowPtr RemoteLibrariesOverlay::FocusNext() {
    if (this->editor->IsVisible()) {
        if (this->editingFrom) {
            return this->editor->FocusNext();
        }
        this->BeginEdit(false);
    }
    return this->GetFocus();
}

IWindowPtr RemoteLibrariesOverlay::FocusPrev() {
    if (this->editor->IsVisible()) {
        if (!this->editingFrom) {
            this->BeginEdit(false);
        }
        return this->editor->FocusPrev();
    }
    return this->GetFocus();
}

bool RemoteLibrariesOverlay::ProcessMouseEvent(const IMouseHandler::Event& event) {
    const auto inside = [&event](const auto& window) {
        return window->IsVisible() && event.x >= window->GetX() && event.x < window->GetX() + window->GetWidth() &&
            event.y >= window->GetY() && event.y < window->GetY() + window->GetHeight();
    };
    if (inside(this->list)) {
        const bool checkbox = event.x - this->list->GetX() < bounded_int(u8cols(checked));
        if (event.Button1Clicked() && (this->editingFrom || checkbox)) {
            const auto first = this->list->GetScrollPosition().firstVisibleEntryIndex;
            const auto index = first + (event.y - this->list->GetY());
            if (index < this->connections.Remotes().size()) {
                if (!this->editingFrom) {
                    this->ToggleTab(index);
                }
                else if (index != this->list->GetSelectedIndex()) {
                    /* ask before moving the selection so cancel keeps the draft with its row. */
                    this->LeaveEditor(index);
                }
            }
            return true;
        }
        if (this->editingFrom) {
            return true;
        }
    }
    if (!this->editingFrom && event.Button1Clicked() && inside(this->editor)) {
        this->BeginEdit(false);
    }
    return OverlayBase::ProcessMouseEvent(event);
}

bool RemoteLibrariesOverlay::KeyPress(const std::string& key) {
    if (key == "^[" || key == "ESC") {
        if (this->editingFrom) {
            this->LeaveEditor();
        }
        else {
            this->Dismiss();
        }
        return true;
    }
    if (!this->list->IsVisible()) {
        return true;
    }
    if (this->editingFrom) {
        if (key == saveKey) {
            this->Save();
        }
        else if (key == "KEY_ENTER") {
            this->FocusNext();
        }
        else {
            return OverlayBase::KeyPress(key);
        }
        return true;
    }
    const auto index = this->list->GetSelectedIndex();
    const auto& remotes = this->connections.Remotes();
    if (key == addKey) {
        this->BeginEdit(true);
    }
    else if (index >= remotes.size()) {
        return false;
    }
    else if (key == " " || key == toggleKey) {
        this->ToggleTab(index);
    }
    else if (key == "ENTER" || key == "KEY_ENTER") {
        if (!this->connections.TabVisible(remotes[index].id)) {
            return true;
        }
        const auto id = remotes[index].id;
        this->ApplyChange(id != this->connections.Active(), [this, id] {
            this->Broadcast(message::SelectLibrary, id);
            this->Dismiss();
        });
    }
    else if (key == editKey || key == "KEY_RIGHT") {
        this->BeginEdit(false);
    }
    else if (key == removeKey || (key == disconnectKey && this->connections.IsOpen(remotes[index].id))) {
        const auto id = remotes[index].id;
        const bool remove = key == removeKey;
        const auto removePrompt =
            this->connections.IsOpen(id) ? "settings_library_confirm_remove_open" : "settings_library_confirm_remove";
        const auto prompt = remove ? removePrompt : "settings_library_confirm_disconnect";
        auto change = [this, id, remove, index] {
            const auto result = remove ? this->connections.Remove(id) : this->connections.Disconnect(id);
            if (result != MC_OK) {
                windowutil::ShowMessage(_TSTR(
                    result == MC_ERROR_STALE_SNAPSHOT ? "settings_library_stale" : "settings_library_save_failed"));
            }
            this->Refresh(index);
        };
        this->ApplyChange(id == this->connections.Active(), std::move(change), _TSTR(prompt));
    }
    else {
        return false;
    }
    return true;
}
