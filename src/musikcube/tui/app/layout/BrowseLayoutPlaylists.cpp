#include <stdafx.h>
#include "BrowseLayout.h"
#include <app/overlay/PlaylistOverlays.h>
#include <app/overlay/SmartPlaylistOverlay.h>
#include <app/util/Locale.h>
#include <app/util/Messages.h>
#include <cursespp/InputOverlay.h>
#include <cursespp/ToastOverlay.h>

using namespace musik::core;
using namespace musik::cube;
using namespace cursespp;

namespace {
    constexpr int noticeMs = 3000;
    constexpr auto editorCapabilities =
        MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS | MC_LIBRARY_CAPABILITY_TRACK_PREDICATES | MC_LIBRARY_CAPABILITY_WRITE;

    bool editable(mc_library_capabilities capabilities) {
        return (capabilities & editorCapabilities) == editorCapabilities;
    }
}

bool BrowseLayout::IsPlaylist() {
    return this->categoryList->GetFieldName() == MC_LIBRARY_CATEGORY_PLAYLISTS;
}

bool BrowseLayout::CanEditTracks() const {
    const auto* entry = this->categoryList->SelectedPlaylist();
    return this->manualEdit != ManualEdit::Saving && entry && entry->kind == MC_PLAYLIST_MANUAL &&
        !this->categoryList->Loading() && this->trackList->HasPlaylist(entry->id) &&
        (this->musikcore.GetLibraryStatus().capabilities & MC_LIBRARY_CAPABILITY_WRITE);
}

void BrowseLayout::SetManualEdit(ManualEdit state) {
    if (state != this->manualEdit) {
        this->manualEdit = state;
        this->UpdatePlaylistHint();
    }
}

void BrowseLayout::UpdatePlaylistHint() {
    if (!this->IsPlaylist()) {
        return;
    }

    auto& row = *this->playlistShortcuts;
    row.RemoveAll();
    if (this->manualEdit == ManualEdit::Saving || this->pendingPlaylistActions) {
        const auto key = this->manualEdit == ManualEdit::Saving ? "smart_saving" : "playlist_loading";
        row.SetStatus(_TSTR(key), Color::ShortcutRowDefault);
        return;
    }

    const auto* entry = this->categoryList->SelectedPlaylist();
    const bool smart = entry && entry->kind == MC_PLAYLIST_SMART;
    const bool modified = this->PlaylistModified();
    const bool editing = this->trackList->IsFocused() && this->CanEditTracks();
    const auto width = static_cast<size_t>(std::max(0, row.GetContentWidth()));
    const auto actions = Hotkeys::Get(Hotkeys::BrowsePlaylistActions);
    const auto full = _TSTR("playlist_actions");
    const bool compact =
        !entry || smart || editing || modified || ShortcutsWindow::ShortcutWidth(actions, full) > width;
    const auto description = compact ? _TSTR("smart_actions") : full;
    row.AddShortcut(actions, description);

    auto used = ShortcutsWindow::ShortcutWidth(actions, description);
    if (editing || modified) {
        /* keep the save key reachable even when there's no room for track controls. */
        const auto save = Hotkeys::Get(Hotkeys::BrowsePlaylistsSave);
        const auto label = _TSTR("button_save");
        used += ShortcutsWindow::ShortcutWidth(save, label);
        const auto count = this->trackList->TrackCount();
        if (editing && count) {
            const auto up = Hotkeys::Get(Hotkeys::PlayQueueMoveUp);
            const auto down = Hotkeys::Get(Hotkeys::PlayQueueMoveDown);
            const auto remove = Hotkeys::Get(Hotkeys::PlayQueueDelete);
            const auto moveUp = _TSTR("playlist_move_up");
            const auto moveDown = _TSTR("playlist_move_down");
            const auto erase = _TSTR("smart_remove");
            const auto moves =
                ShortcutsWindow::ShortcutWidth(up, moveUp) + ShortcutsWindow::ShortcutWidth(down, moveDown);
            const auto deletion = ShortcutsWindow::ShortcutWidth(remove, erase);

            if (used + deletion <= width) {
                if (count > 1 && used + deletion + moves <= width) {
                    row.AddShortcut(up, moveUp);
                    row.AddShortcut(down, moveDown);
                }
                row.AddShortcut(remove, erase);
            }
        }
        row.AddShortcut(save, label, Color(modified ? Color::Banner : Color::ButtonDefault));
    }
    else if (this->categoryList->ListingFailed()) {
        row.SetStatus(_TSTR("playlist_open_failed"), Color::TextError);
    }
    else if (!entry) {
        const auto key = this->categoryList->Loading()
            ? "playlist_loading"
            : this->currentFilter.empty() ? "playlist_empty" : "playlist_no_names";
        row.SetStatus(_TSTR(key), Color::ShortcutRowDefault);
    }
    else if (smart) {
        const auto caps = this->musikcore.GetLibraryStatus().capabilities;
        const auto add = [&](Hotkeys::Id command, const char* label) {
            const auto key = Hotkeys::Get(command);
            const auto value = _TSTR(label);
            const auto cells = ShortcutsWindow::ShortcutWidth(key, value);
            if (used + cells <= width) {
                row.AddShortcut(key, value);
                used += cells;
            }
        };
        if (caps & MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS) {
            add(Hotkeys::BrowsePlaylistsEditRules, editable(caps) ? "smart_edit" : "smart_view");
        }
        if ((caps & MC_LIBRARY_CAPABILITY_WRITE) && this->trackList->HasPlaylist(entry->id)) {
            add(Hotkeys::BrowsePlaylistsFixedCopy, "playlist_fixed_copy");
        }
    }
}

void BrowseLayout::OnPlaylistChanged(const mc_playlist_event* event) {
    if (!this->IsPlaylist()) {
        return;
    }
    if (this->PlaylistModified()) {
        /* a full save would overwrite membership changes made outside this editor. */
        if (this->manualEdit == ManualEdit::Modified && event &&
            event->payload.playlist_id == this->categoryList->GetSelectedId() &&
            (event->type == MC_PLAYLIST_CONTENTS_CHANGED || event->type == MC_PLAYLIST_DELETED))
        {
            this->SetManualEdit(ManualEdit::Conflict);
        }
        return;
    }
    /* a rule edit can also change the name and owner. unrelated changes
    should leave the open snapshot and any pending copy prompt intact. */
    this->categoryList->RefreshPlaylists();
    if (!event || event->payload.playlist_id == this->categoryList->GetSelectedId()) {
        if (event && event->type == MC_PLAYLIST_DELETED) {
            this->trackList->Reset();
        }
        else if (!event || event->type == MC_PLAYLIST_CONTENTS_CHANGED) {
            this->RequeryTrackList(true);
        }
    }
}

bool BrowseLayout::CanSelectPlaylist(int64_t id) {
    if (!this->PlaylistModified()) {
        return true;
    }
    this->ConfirmPendingPlaylistEdits([this, id] {
        this->categoryList->Requery(id);
    });
    return false;
}

void BrowseLayout::JumpToPlaylist(int64_t id) {
    /* a delayed write can finish after the user has started editing another playlist. */
    if (this->PlaylistModified()) {
        return;
    }
    if (!this->IsPlaylist()) {
        this->SwitchCategory(MC_LIBRARY_CATEGORY_PLAYLISTS);
    }
    if (!this->currentFilter.empty()) {
        this->categoryListFilter->SetText("");
        this->currentFilter.clear();
        this->Remove(message::RequeryCategoryList);
        ToastOverlay::Show(_TSTR("playlist_cleared"), noticeMs);
    }
    this->SetFocus(this->categoryList);
    if (this->categoryList->GetSelectedId() == id && this->trackList->HasPlaylist(id)) {
        this->RequeryTrackList(true);
    }
    this->categoryList->Requery("", id);
}

bool BrowseLayout::ProcessPlaylistOperation(const std::string& key) {
    if (!this->IsPlaylist() || this->GetFocus() == this->categoryListFilter) {
        return false;
    }
    if (Hotkeys::Is(Hotkeys::BrowsePlaylistActions, key)) {
        this->ShowPlaylistActions();
        return true;
    }
    for (auto command : { Hotkeys::BrowsePlaylistsNew, Hotkeys::BrowsePlaylistsNewSmart,
             Hotkeys::BrowsePlaylistsEditRules, Hotkeys::BrowsePlaylistsFixedCopy, Hotkeys::BrowsePlaylistsSave,
             Hotkeys::BrowsePlaylistsRename, Hotkeys::BrowsePlaylistsDelete })
    {
        if (Hotkeys::Is(command, key)) {
            if ((command == Hotkeys::BrowsePlaylistsRename || command == Hotkeys::BrowsePlaylistsDelete) &&
                this->GetFocus() != this->categoryList)
            {
                return false;
            }
            this->PlaylistCommand(command);
            return true;
        }
    }
    return false;
}

void BrowseLayout::ShowPlaylistActions() {
    /* a refresh keeps the selected row visible while the names and tracks
    reload independently. build the menu once both replies have arrived. */
    const auto* entry = this->categoryList->SelectedPlaylist();
    if (entry && (this->categoryList->Loading() || this->trackList->Loading())) {
        this->pendingPlaylistActions = entry->id;
        this->UpdatePlaylistHint();
        return;
    }
    const auto caps = this->musikcore.GetLibraryStatus().capabilities;
    const bool write = caps & MC_LIBRARY_CAPABILITY_WRITE;
    PlaylistMenu menu(PlaylistMenu::Style::Actions);
    const auto add = [&](const char* label, Hotkeys::Id command) {
        menu.Add(_TSTR(label), [this, command, id = this->categoryList->GetSelectedId()] {
            if (id == this->categoryList->GetSelectedId()) {
                this->PlaylistCommand(command);
            }
        });
    };
    if (entry) {
        if (entry->kind == MC_PLAYLIST_SMART) {
            if (caps & MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS) {
                add(editable(caps) ? "smart_edit" : "smart_view", Hotkeys::BrowsePlaylistsEditRules);
            }
            if (write && this->trackList->HasPlaylist(entry->id)) {
                add("smart_copy", Hotkeys::BrowsePlaylistsFixedCopy);
            }
        }
        else if (this->CanEditTracks()) {
            if (this->GetFocus() == this->trackList || this->PlaylistModified()) {
                add("smart_save", Hotkeys::BrowsePlaylistsSave);
            }
            if (this->GetFocus() != this->trackList) {
                menu.Add(_TSTR("playlist_edit_tracks"), [this, id = entry->id] {
                    if (this->categoryList->GetSelectedId() == id && this->CanEditTracks()) {
                        this->SetFocus(this->trackList);
                    }
                });
            }
        }
        if (write) {
            add("playqueue_overlay_rename_playlist_title", Hotkeys::BrowsePlaylistsRename);
            add("playqueue_overlay_delete_playlist_title", Hotkeys::BrowsePlaylistsDelete);
        }
    }
    if (editable(caps)) {
        add("smart_new", Hotkeys::BrowsePlaylistsNewSmart);
    }
    if (write) {
        add("playlist_new", Hotkeys::BrowsePlaylistsNew);
    }
    if (!this->currentFilter.empty()) {
        menu.Add(_TSTR("playlist_clear"), [this] {
            this->ConfirmPendingPlaylistEdits([this] {
                this->categoryListFilter->SetText("");
            });
        });
    }
    menu.Add(_TSTR("smart_refresh"), [this] {
        this->ConfirmPendingPlaylistEdits([this] {
            this->OnPlaylistChanged();
        });
    });
    menu.Show(_TSTR("playlist_actions"), this->playlistWork.CurrentToken());
}

void BrowseLayout::PlaylistCommand(Hotkeys::Id command) {
    if (!this->IsPlaylist()) {
        return;
    }
    if (this->PlaylistModified() && command != Hotkeys::BrowsePlaylistsSave) {
        this->ConfirmPendingPlaylistEdits([this, command, id = this->categoryList->GetSelectedId()] {
            if (this->categoryList->GetSelectedId() == id) {
                this->PlaylistCommand(command);
            }
        });
        return;
    }
    const auto token = this->playlistWork.CurrentToken();
    const auto* entry = this->categoryList->SelectedPlaylist();
    try {
        auto current = this->musikcore.GetLibrary();
        if (!current) {
            return;
        }
        const auto caps = current->GetStatus().capabilities;
        if (command == Hotkeys::BrowsePlaylistsNewSmart && editable(caps)) {
            SmartPlaylistOverlay::ShowEditor(this->musikcore, 0);
            return;
        }
        if (command == Hotkeys::BrowsePlaylistsEditRules && entry && entry->kind == MC_PLAYLIST_SMART &&
            (caps & MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS))
        {
            SmartPlaylistOverlay::ShowEditor(this->musikcore, entry->id);
            return;
        }
        if (!(caps & MC_LIBRARY_CAPABILITY_WRITE)) {
            ToastOverlay::Show(_TSTR("playlist_read_only"), noticeMs);
            return;
        }

        auto target = std::make_shared<api::Library>(std::move(*current));
        const auto jumpToSaved = [this, selected = this->categoryList->GetSelectedId()](int64_t id) {
            if (this->IsPlaylist() && this->categoryList->GetSelectedId() == selected) {
                this->JumpToPlaylist(id);
            }
        };
        if (command == Hotkeys::BrowsePlaylistsNew) {
            PlaylistOverlays::ShowSavePlaylistOverlay(
                this->musikcore, target, token, {}, target->MakeTrackList(nullptr, 0), jumpToSaved);
        }
        else if (!entry || this->categoryList->Loading()) {
            return;
        }
        else if (command == Hotkeys::BrowsePlaylistsRename) {
            PlaylistOverlays::ShowRenamePlaylistOverlay(this->musikcore, target, token, *entry, jumpToSaved);
        }
        else if (command == Hotkeys::BrowsePlaylistsDelete) {
            PlaylistOverlays::ShowDeletePlaylistOverlay(this->musikcore, target, token, *entry, [this](int64_t) {
                if (this->IsPlaylist() && !this->PlaylistModified()) {
                    this->categoryList->RefreshPlaylists();
                }
            });
        }
        else if (command == Hotkeys::BrowsePlaylistsFixedCopy && entry->kind == MC_PLAYLIST_SMART) {
            this->CopyPlaylist(entry->id, target);
        }
        else if (command == Hotkeys::BrowsePlaylistsSave) {
            if (entry->kind == MC_PLAYLIST_MANUAL) {
                this->SaveManual([this] { this->SetFocus(this->categoryList); });
            }
            else {
                ToastOverlay::Show(_TSTR("playlist_edit_rules_hint"), noticeMs);
            }
        }
    }
    catch (const api::Error& error) {
        ToastOverlay::Show(error.what(), noticeMs);
    }
}

void BrowseLayout::CopyPlaylist(int64_t id, std::shared_ptr<const api::Library> target) {
    if (!this->trackList->HasPlaylist(id)) {
        return;
    }
    auto prompt = std::make_shared<InputOverlay>(_TSTR("button_cancel"), _TSTR("button_save"));
    prompt->SetTitle(_TSTR("smart_copy"))
        .SetWidth(44)
        .SetInputAcceptedCallback(this->playlistWork.Wrap(
            [this, id, target, result = this->trackList->ResultToken()](const std::string& name) {
                /* the prompt may have outlived a refresh, even for the same playlist. */
                if (!result.IsCurrent() || this->categoryList->GetSelectedId() != id ||
                    !this->trackList->HasPlaylist(id) || this->categoryList->Loading())
                {
                    ToastOverlay::Show(_TSTR("playlist_changed"), noticeMs);
                    return;
                }
                try {
                    const auto library = this->musikcore.GetLibrary();
                    if (!library || !library->SameLibrary(*target) ||
                        !(library->GetStatus().capabilities & MC_LIBRARY_CAPABILITY_WRITE))
                    {
                        ToastOverlay::Show(_TSTR("playlist_changed"), noticeMs);
                        return;
                    }
                    library->SavePlaylist(this->musikcore, 0, name, *this->trackList->Tracks(),
                        this->playlistWork.Wrap([this, result, id](mc_result status, int64_t saved, std::string_view error) {
                            if (status == MC_OK) {
                                if (result.IsCurrent() && this->IsPlaylist() && this->categoryList->GetSelectedId() == id) {
                                    this->SetManualEdit(ManualEdit::Clean);
                                    this->JumpToPlaylist(saved);
                                }
                            }
                            else {
                                if (status == MC_ERROR_OUTCOME_UNKNOWN) {
                                    this->OnPlaylistChanged();
                                }
                                ToastOverlay::Show(api::Error(status, error).what(), noticeMs);
                            }
                        }));
                }
                catch (const api::Error& error) {
                    ToastOverlay::Show(error.what(), noticeMs);
                }
            }));
    App::Overlays().Push(prompt);
}

bool BrowseLayout::ProcessEditOperation(const std::string& key) {
    if (this->GetFocus() != this->trackList || !this->IsPlaylist()) {
        return false;
    }

    const bool up = Hotkeys::Is(Hotkeys::PlayQueueMoveUp, key);
    const bool down = Hotkeys::Is(Hotkeys::PlayQueueMoveDown, key);
    const bool erase = Hotkeys::Is(Hotkeys::PlayQueueDelete, key);
    if (!up && !down && !erase) {
        return false;
    }

    if (!this->CanEditTracks()) {
        return true;
    }

    auto ids = this->trackList->TrackIds();
    const auto selected = this->trackList->GetSelectedTrackIndex();
    if (selected >= ids.size()) {
        return false;
    }

    auto to = selected;
    if (erase) {
        ids.erase(ids.begin() + selected);
    }
    else if (up && selected > 0) {
        --to;
        std::swap(ids[selected], ids[to]);
    }
    else if (down && selected + 1 < ids.size()) {
        ++to;
        std::swap(ids[selected], ids[to]);
    }
    else {
        return true;
    }

    this->trackList->SetEditedTrackIds(ids, to);
    if (!this->PlaylistModified()) {
        this->SetManualEdit(ManualEdit::Modified);
    }
    return true;
}

void BrowseLayout::ConfirmPendingPlaylistEdits(std::function<void()> next) {
    if (!this->PlaylistModified()) {
        next();
        return;
    }
    if (this->manualEdit == ManualEdit::Saving) {
        return;
    }
    PlaylistMenu menu;
    menu.Add(_TSTR("smart_save"), [this, next] {
        this->SaveManual(next);
    });
    menu.Add(_TSTR("smart_discard"), [this, next] {
        this->FinishManualEdit(next);
    });
    menu.Add(_TSTR("button_cancel"), [] {
    });
    menu.Show(_TSTR("playlist_unsaved"), this->playlistWork.CurrentToken(), 2);
}

void BrowseLayout::FinishManualEdit(const std::function<void()>& next) {
    this->SetManualEdit(ManualEdit::Clean);
    /* rename and delete need the selected entry before a refresh marks the list as loading.
    a library change can close this layout, so check the token before using it again. */
    const auto token = this->playlistWork.CurrentToken();
    next();
    if (token.IsCurrent() && this->IsPlaylist()) {
        this->OnPlaylistChanged();
    }
}

void BrowseLayout::SaveManual(std::function<void()> next) {
    if (!this->PlaylistModified()) {
        next();
        return;
    }
    const auto* entry = this->categoryList->SelectedPlaylist();
    if (!entry || entry->kind != MC_PLAYLIST_MANUAL || !this->trackList->HasPlaylist(entry->id)) {
        return;
    }
    try {
        auto library = this->musikcore.GetLibrary();
        if (!library || !(library->GetStatus().capabilities & MC_LIBRARY_CAPABILITY_WRITE)) {
            return;
        }
        if (this->manualEdit == ManualEdit::Conflict) {
            PlaylistMenu menu;
            menu.Add(_TSTR("smart_save_as"), [this, id = entry->id, library = std::make_shared<api::Library>(std::move(*library))] {
                this->CopyPlaylist(id, library);
            });
            menu.Add(_TSTR("smart_reload"), [this] {
                this->SetManualEdit(ManualEdit::Clean);
                this->OnPlaylistChanged();
            });
            menu.Add(_TSTR("button_cancel"), [] {});
            menu.Show(_TSTR("playlist_conflict"), this->playlistWork.CurrentToken(), 2);
            return;
        }
        if (this->manualEdit == ManualEdit::Saving) {
            return;
        }
        auto saved = this->playlistWork.Wrap(
            [this, next, result = this->trackList->ResultToken()](mc_result status, int64_t, std::string_view error) {
                if (status != MC_OK || !result.IsCurrent()) {
                    this->SetManualEdit(ManualEdit::Conflict);
                    if (status != MC_OK) {
                        ToastOverlay::Show(api::Error(status, error).what(), noticeMs);
                    }
                }
                else {
                    this->FinishManualEdit(next);
                }
            });
        library->SavePlaylist(this->musikcore, entry->id, {}, *this->trackList->Tracks(), std::move(saved));
        this->SetManualEdit(ManualEdit::Saving);
    }
    catch (const api::Error& error) {
        ToastOverlay::Show(error.what(), noticeMs);
    }
}
