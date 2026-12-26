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
#include "PlaylistOverlays.h"
#include <app/model/Playlists.h>
#include <app/util/Locale.h>
#include <app/util/WindowUtil.h>
#include <cursespp/App.h>
#include <cursespp/DialogOverlay.h>
#include <cursespp/InputOverlay.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <musikcore/common/Utf8.h>
#include <musikcore/log.hpp>
#include <algorithm>
#include <utility>

using namespace cursespp;
using namespace musik::core;
using namespace musik::cube;

namespace {
    constexpr int defaultOverlayWidth = 30;
    constexpr int pickerWidth = 48;
    constexpr int actionsWidth = 35;
    int64_t lastPlaylistId = -1;

    bool canWrite(api::Context& context, const api::Library& target) {
        const auto current = context.GetLibrary();
        return current && current->SameLibrary(target) &&
            (target.GetStatus().capabilities & MC_LIBRARY_CAPABILITY_WRITE);
    }

    std::string playlistLabel(const api::PlaylistEntry& entry) {
        const auto kind = _TSTR(entry.kind == MC_PLAYLIST_SMART ? "smart_kind" : "playlist_regular");
        return entry.name + " · " + kind + " · " + PlaylistOwnerLabel(entry) + " #" + std::to_string(entry.id);
    }

    void showPlaylistPicker(const std::string& title, bool allowCreate, std::vector<api::PlaylistEntry> playlists,
        int64_t preferredId, PlaylistOverlays::PlaylistPickedCallback picked)
    {
        auto adapter = std::make_shared<SimpleScrollAdapter>();
        adapter->SetSelectable(true);
        if (allowCreate) {
            adapter->AddEntry(_TSTR("playqueue_overlay_new"));
        }
        for (size_t i = 0; i < playlists.size(); ++i) {
            adapter->AddEntry(PlaylistRowLabel(playlists, i));
        }

        const auto preferred = std::find_if(playlists.begin(), playlists.end(), [preferredId](const auto& playlist) {
            return playlist.id == preferredId;
        });
        /* the optional first row creates a playlist and has no entry in the library result. */
        const size_t offset = allowCreate ? 1 : 0;
        const size_t selected = preferred == playlists.end()
            ? 0
            : static_cast<size_t>(std::distance(playlists.begin(), preferred)) + offset;

        auto dialog = std::make_shared<ListOverlay>();
        dialog->SetAdapter(adapter)
            .SetTitle(title)
            .SetWidth(_DIMEN("playqueue_playlist_list_overlay_width", defaultOverlayWidth))
            .SetSelectedIndex(selected)
            .SetItemSelectedCallback([offset, picked = std::move(picked), playlists = std::move(playlists)](
                ListOverlay*, IScrollAdapterPtr, size_t index) {
                if (index < offset) {
                    picked(api::PlaylistEntry {});
                }
                else if (index - offset < playlists.size()) {
                    picked(playlists[index - offset]);
                }
            });
        App::Overlays().Push(dialog);
    }

    api::PlaylistWriteCompletion playlistCompletion(
        AsyncCallbackScope::Token token, std::function<void(int64_t)> succeeded)
    {
        return [token, succeeded = std::move(succeeded)](mc_result status, int64_t id, std::string_view error) {
            if (!token.IsCurrent()) {
                return;
            }
            if (status != MC_OK) {
                windowutil::ShowMessage(api::Error(status, error).what());
            }
            else if (succeeded) {
                succeeded(id);
            }
        };
    }

    void showTrackWriteError(const api::Error& error) {
        windowutil::ShowMessage(
            error.Result() == MC_ERROR_NOT_FOUND ? _TSTR("playqueue_overlay_cannot_save_tracks") : error.what());
    }
}

PlaylistMenu::PlaylistMenu(Style style)
: style(style)
, adapter(std::make_shared<SimpleScrollAdapter>()) {
}

void PlaylistMenu::Add(const std::string& label, std::function<void()> action) {
    this->adapter->AddEntry(label);
    this->actions.push_back(std::move(action));
}

std::shared_ptr<ListOverlay> PlaylistMenu::Show(
    const std::string& title, AsyncCallbackScope::Token token, size_t selected)
{
    const bool picker = this->style == Style::Picker;
    auto dialog = picker
        ? std::make_shared<ListOverlay>(_TSTR("button_cancel"), _TSTR("button_select"))
        : std::make_shared<ListOverlay>();
    this->adapter->SetSelectable(true);
    dialog->SetTitle(title)
        .SetWidth(picker
            ? _DIMEN("playlist_menu_width", pickerWidth)
            : _DIMEN("playqueue_playlist_list_overlay_width", actionsWidth))
        .SetAdapter(this->adapter)
        .SetSelectedIndex(selected)
        .SetItemSelectedCallback(
            [token, actions = std::move(this->actions)](ListOverlay*, IScrollAdapterPtr, size_t index) {
                if (token.IsCurrent() && index < actions.size()) {
                    actions[index]();
                }
            });
    App::Overlays().Push(dialog);
    return dialog;
}

void PlaylistOverlays::ShowPlaylistPicker(api::Context& musikcore, const api::Library& library,
    const std::string& title, PickerPurpose purpose, AsyncCallbackScope::Token token, PlaylistPickedCallback picked,
    int64_t preferredId)
{
    if (purpose != PickerPurpose::Load && !canWrite(musikcore, library)) {
        windowutil::ShowMessage(_TSTR("playlist_read_only"));
        return;
    }
    library.ListPlaylists(musikcore,
        [title, purpose, token, picked = std::move(picked), preferredId](
            mc_result status, std::vector<api::PlaylistEntry> playlists, std::string_view) mutable {
            if (!token.IsCurrent() || status != MC_OK) {
                return;
            }
            const bool allowCreate = purpose == PickerPurpose::WriteTracks;
            if (allowCreate) {
                std::erase_if(playlists, [](const auto& entry) {
                    return entry.kind != MC_PLAYLIST_MANUAL;
                });
            }
            else {
                GroupPlaylists(playlists);
            }
            if (!allowCreate && playlists.empty()) {
                windowutil::ShowMessage(_TSTR("playqueue_overlay_load_playlists_none_message"));
                return;
            }

            showPlaylistPicker(title, allowCreate, std::move(playlists), preferredId,
                [token, picked = std::move(picked)](const api::PlaylistEntry& playlist) {
                    if (token.IsCurrent()) {
                        picked(playlist);
                    }
                });
        });
}

void PlaylistOverlays::ShowAddToPlaylistPicker(
    api::Context& musikcore, AsyncCallbackScope::Token token, api::TrackList tracks)
{
    auto selectedLibrary = musikcore.GetLibrary();
    if (!selectedLibrary || !token.IsCurrent() || !tracks.Size()) {
        return;
    }
    try {
        if (!tracks.Ref(0).GetLibrary().SameLibrary(*selectedLibrary)) {
            windowutil::ShowMessage(_TSTR("playqueue_overlay_cannot_save_tracks"));
            return;
        }
    }
    catch (const api::Error& error) {
        showTrackWriteError(error);
        return;
    }
    auto target = std::make_shared<api::Library>(std::move(*selectedLibrary));
    auto write = [&musikcore, target, token, tracks = std::make_shared<api::TrackList>(std::move(tracks))](
        int64_t id, const std::string& name) {
        if (!token.IsCurrent()) {
            return;
        }
        const auto complete = playlistCompletion(token, [](int64_t id) {
            if (id > 0) {
                lastPlaylistId = id;
                windowutil::ExtendMenuSelectionTimeout();
            }
        });
        try {
            if (!canWrite(musikcore, *target)) {
                windowutil::ShowMessage(_TSTR("playlist_read_only"));
                return;
            }
            if (id) {
                target->AppendTracksToPlaylist(musikcore, id, *tracks, complete);
            }
            else {
                target->SavePlaylist(musikcore, 0, name, *tracks, complete);
            }
        }
        catch (const api::Error& error) {
            showTrackWriteError(error);
        }
    };

    try {
        ShowPlaylistPicker(
            musikcore, *target, _TSTR("playqueue_overlay_select_playlist_title"), PickerPurpose::WriteTracks, token,
            [write = std::move(write)](const api::PlaylistEntry& playlist) mutable {
                if (playlist.kind != MC_PLAYLIST_MANUAL) {
                    return;
                }
                if (playlist.id) {
                    write(playlist.id, {});
                }
                else {
                    ShowPlaylistNameOverlay(_TSTR("playqueue_overlay_playlist_name_title"), {},
                        [write = std::move(write)](const std::string& name) {
                            write(0, name);
                        });
                }
            },
            windowutil::MenuSelectionExpired() ? 0 : lastPlaylistId);
    }
    catch (const api::Error& error) {
        windowutil::ShowMessage(error.what());
    }
}

void PlaylistOverlays::ShowSavePlaylistOverlay(api::Context& musikcore, std::shared_ptr<const api::Library> target,
    AsyncCallbackScope::Token token, const api::PlaylistEntry& playlist, api::TrackList tracks,
    std::function<void(int64_t)> saved)
{
    if (playlist.kind != MC_PLAYLIST_MANUAL) {
        windowutil::ShowMessage(_TSTR("playlist_edit_rules_hint"));
        return;
    }
    /* keep the captured order and destination until the confirmation is answered. */
    auto save = [&musikcore, target, token, id = playlist.id,
        tracks = std::make_shared<api::TrackList>(std::move(tracks)),
        completed = playlistCompletion(token, std::move(saved))](const std::string& name) {
        if (token.IsCurrent()) {
            try {
                if (!canWrite(musikcore, *target)) {
                    windowutil::ShowMessage(_TSTR("playlist_read_only"));
                    return;
                }
                target->SavePlaylist(musikcore, id, name, *tracks, completed);
            }
            catch (const api::Error& error) {
                showTrackWriteError(error);
            }
        }
    };

    if (playlist.id) {
        ShowPlaylistConfirmation(
            "playqueue_overlay_confirm_overwrite_message", playlistLabel(playlist), [save = std::move(save)] {
                save({});
            });
    }
    else {
        ShowPlaylistNameOverlay(_TSTR("playqueue_overlay_new_playlist_name_title"), {}, std::move(save));
    }
}

void PlaylistOverlays::ShowRenamePlaylistOverlay(api::Context& musikcore, std::shared_ptr<const api::Library> target,
    AsyncCallbackScope::Token token, const api::PlaylistEntry& playlist, std::function<void(int64_t)> renamed)
{
    ShowPlaylistNameOverlay(_TSTR("playqueue_overlay_new_playlist_name_title") + " #" + std::to_string(playlist.id),
        playlist.name,
        [&musikcore, target, token, id = playlist.id, completed = playlistCompletion(token, std::move(renamed))](
            const std::string& name) {
            if (token.IsCurrent()) {
                try {
                    if (!canWrite(musikcore, *target)) {
                        windowutil::ShowMessage(_TSTR("playlist_read_only"));
                        return;
                    }
                    target->RenamePlaylist(musikcore, id, name, completed);
                }
                catch (const api::Error& error) {
                    musik::core::api::WriteLog(MC_LOG_ERROR, "PlaylistOverlays", error.what());
                }
            }
        });
}

void PlaylistOverlays::ShowDeletePlaylistOverlay(api::Context& musikcore, std::shared_ptr<const api::Library> target,
    AsyncCallbackScope::Token token, const api::PlaylistEntry& playlist, std::function<void(int64_t)> deleted)
{
    ShowPlaylistConfirmation("playqueue_overlay_confirm_delete_message", playlistLabel(playlist),
        [&musikcore, target, token, id = playlist.id, completed = playlistCompletion(token, std::move(deleted))] {
            if (token.IsCurrent()) {
                try {
                    if (!canWrite(musikcore, *target)) {
                        windowutil::ShowMessage(_TSTR("playlist_read_only"));
                        return;
                    }
                    target->DeletePlaylist(musikcore, id, completed);
                }
                catch (const api::Error& error) {
                    musik::core::api::WriteLog(MC_LOG_ERROR, "PlaylistOverlays", error.what());
                }
            }
        });
}

void PlaylistOverlays::ShowPlaylistNameOverlay(
    const std::string& title, const std::string& name, std::function<void(const std::string&)> accepted)
{
    auto dialog = std::make_shared<InputOverlay>();
    dialog->SetTitle(title)
        .SetWidth(_DIMEN("playqueue_playlist_name_overlay_width", defaultOverlayWidth))
        .SetText(name)
        .SetInputAcceptedCallback([accepted = std::move(accepted)](const std::string& value) {
            if (!value.empty()) {
                accepted(value);
            }
        });
    App::Overlays().Push(dialog);
}

void PlaylistOverlays::ShowPlaylistConfirmation(
    const std::string& messageKey, const std::string& name, std::function<void()> accepted)
{
    auto dialog = std::make_shared<DialogOverlay>();
    dialog->SetTitle(_TSTR("default_overlay_title"))
        .SetMessage(u8fmt(_TSTR(messageKey), name.c_str()))
        .AddButton("^[", "ESC", _TSTR("button_no"))
        .AddButton("KEY_ENTER", "ENTER", _TSTR("button_yes"), [accepted](const std::string&) {
            accepted();
        });
    App::Overlays().Push(dialog);
}
