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
#include "PlayQueueOverlays.h"
#include "PlaylistOverlays.h"
#include <app/util/Locale.h>
#include <app/util/MagicConstants.h>
#include <app/util/Messages.h>
#include <app/util/WindowUtil.h>
#include <cursespp/App.h>
#include <cursespp/ListOverlay.h>
#include <cursespp/SimpleScrollAdapter.h>
#include <musikcore/library.h>
#include <musikcore/log.hpp>
#include <musikcore/message.hpp>
#include <charconv>
#include <functional>

using namespace musik;
using namespace musik::core;
using namespace musik::core::runtime;
using namespace musik::cube;
using namespace cursespp;

using Adapter = cursespp::SimpleScrollAdapter;

static constexpr int defaultOverlayWidth = 30;
static size_t lastTrackOverlayIndex = 0;
static size_t lastCategoryOverlayIndex = 0;

void PlayQueueOverlays::ShowQueueError(const api::Playback& playback, mc_result status) {
    if (status == MC_ERROR_LIBRARY_MISMATCH) {
        const bool remote = playback.Status().destination == MC_PLAYBACK_DESTINATION_REMOTE;
        windowutil::ShowMessage(remote ? _TSTR("playqueue_remote_library_mismatch") : _TSTR("playqueue_library_mismatch"));
    }
    else if (status == MC_ERROR_NOT_FOUND) {
        windowutil::ShowMessage(_TSTR("playqueue_unavailable"));
    }
    else if (status != MC_OK) {
        windowutil::ShowMessage(api::Error(status).what());
    }
}

static void readCategoryId(api::Context& musikcore, const api::TrackRef& track,
    AsyncCallbackScope::Token token, const char* field, std::function<void(int64_t)> resolved)
{
    track.Read(musikcore, { field },
        [token, field, resolved = std::move(resolved)](mc_result status, api::TrackPage page, std::string_view) {
            if (!token.IsCurrent() || status != MC_OK || !page.Size()) {
                return;
            }

            const auto value = page.Track(0).Value(field);
            if (!value.empty()) {
                int64_t id = 0;
                const auto end = value.data() + value.size();
                const auto parsed = std::from_chars(value.data(), end, id);
                if (parsed.ec == std::errc{} && parsed.ptr == end) {
                    try {
                        resolved(id);
                    }
                    catch (const api::Error& error) {
                        musik::core::api::WriteLog(MC_LOG_ERROR, "PlayQueueOverlays", error.what());
                    }
                }
            }
        });
}

static void handleJumpTo(api::Context& musikcore, const api::TrackRef& track,
    AsyncCallbackScope::Token token, size_t index, IMessageQueue& messageQueue)
{
    constexpr const char* fields[] = {
        MC_TRACK_FIELD_ALBUM_ID, MC_TRACK_FIELD_VISUAL_ARTIST_ID, MC_TRACK_FIELD_VISUAL_GENRE_ID
    };
    constexpr int64_t categories[] = {
        cube::message::category::Album, cube::message::category::Artist, cube::message::category::Genre
    };
    auto trackLibrary = std::make_shared<api::Library>(track.GetLibrary());
    readCategoryId(musikcore, track, token, fields[index],
        [&messageQueue, trackLibrary, category = categories[index]](int64_t id) {
            messageQueue.Broadcast(std::make_shared<CategoryJump>(std::move(*trackLibrary), category, id));
        });
}

void PlayQueueOverlays::ShowAddTrackOverlay(
    IMessageQueue& messageQueue,
    api::Context& musikcore,
    AsyncCallbackScope::Token token,
    api::TrackRef track,
    bool allowPlayNow,
    AddToPlaylistCallback addToPlaylist)
{
    enum TrackActionIndex : size_t {
        JumpToAlbum,
        JumpToArtist,
        JumpToGenre,
        AddToPlaylist,
        Prepend,
        Append,
        PlayNext,
        PlayNow
    };

    auto adapter = std::make_shared<Adapter>();
    adapter->AddEntry(_TSTR("playqueue_overlay_album_jump_to"));
    adapter->AddEntry(_TSTR("playqueue_overlay_artist_jump_to"));
    adapter->AddEntry(_TSTR("playqueue_overlay_genre_jump_to"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_playlist"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_start_of_queue"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_end_in_queue"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_as_next_in_queue"));
    if (allowPlayNow) {
        adapter->AddEntry(_TSTR("playqueue_overlay_track_play_now"));
    }
    adapter->SetSelectable(true);

    size_t selectedIndex = 0;
    if (!windowutil::MenuSelectionExpired()) {
        selectedIndex = std::min(lastTrackOverlayIndex, size_t(allowPlayNow ? PlayNow : PlayNext));
    }

    auto dialog = std::make_shared<ListOverlay>();

    dialog->SetAdapter(adapter)
        .SetTitle(_TSTR("playqueue_overlay_track_actions_title"))
        .SetWidth(_DIMEN("playqueue_playlist_add_to_queue_overlay_width", defaultOverlayWidth))
        .SetSelectedIndex(selectedIndex)
        .SetItemSelectedCallback(
            [track = std::make_shared<api::TrackRef>(std::move(track)), token, allowPlayNow,
                addToPlaylist, &messageQueue, &musikcore]
            (ListOverlay*, IScrollAdapterPtr, size_t index) {
                if (!token.IsCurrent() || index > (allowPlayNow ? PlayNow : PlayNext)) {
                    return;
                }
                lastTrackOverlayIndex = index;
                windowutil::ExtendMenuSelectionTimeout();

                try {
                    if (index >= Prepend) {
                        constexpr mc_playback_track_action actions[] = {
                            MC_PLAYBACK_TRACK_PREPEND, MC_PLAYBACK_TRACK_APPEND,
                            MC_PLAYBACK_TRACK_PLAY_NEXT, MC_PLAYBACK_TRACK_PLAY_NOW
                        };
                        auto playback = musikcore.GetPlayback();
                        ShowQueueError(playback, playback.UseTrack(*track, actions[index - Prepend]));
                    }
                    else if (index == AddToPlaylist) {
                        const auto id = track->Id();
                        auto selection = track->GetLibrary().MakeTrackList(&id, 1);
                        if (addToPlaylist) {
                            addToPlaylist(std::move(selection));
                        }
                        else {
                            PlaylistOverlays::ShowAddToPlaylistPicker(musikcore, token, std::move(selection));
                        }
                    }
                    else {
                        handleJumpTo(musikcore, *track, token, index, messageQueue);
                    }
                }
                catch (const api::Error& error) {
                    musik::core::api::WriteLog(MC_LOG_ERROR, "PlayQueueOverlays", error.what());
                }
            });

    cursespp::App::Overlays().Push(dialog);
}

static void openCategoryTracks(api::Context& musikcore, const api::Library& library,
    const std::string& field, const std::string& value, int64_t id, api::TrackSearchCompletion completion)
{
    if (field == MagicConstants::DirectoryCategoryType) {
        library.OpenDirectory(musikcore, value, std::move(completion));
    }
    else if (field == MC_LIBRARY_CATEGORY_PLAYLISTS) {
        library.OpenPlaylist(musikcore, id, std::move(completion));
    }
    else {
        library.OpenCategory(musikcore, field, id, MC_TRACK_SEARCH_ALBUM, std::move(completion));
    }
}

void PlayQueueOverlays::ShowAddCategoryOverlay(
    api::Context& musikcore,
    AsyncCallbackScope::Token token,
    const std::string& fieldColumn,
    const std::string& fieldValue,
    int64_t fieldId,
    AddToPlaylistCallback addToPlaylist)
{
    auto library = musikcore.GetLibrary();
    if (!library) {
        return;
    }
    auto adapter = std::make_shared<Adapter>();
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_playlist"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_start_of_queue"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_end_in_queue"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_as_next_in_queue"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_hotswap_queue"));
    adapter->SetSelectable(true);

    size_t selectedIndex = 0;
    if (!windowutil::MenuSelectionExpired()) {
        selectedIndex = lastCategoryOverlayIndex;
    }

    auto dialog = std::make_shared<ListOverlay>();

    dialog->SetAdapter(adapter)
        .SetTitle(_TSTR("playqueue_overlay_add_category_title"))
        .SetWidth(_DIMEN("playqueue_playlist_add_to_queue_overlay_width", defaultOverlayWidth))
        .SetSelectedIndex(selectedIndex)
        .SetItemSelectedCallback(
            [&musikcore, token, fieldColumn, fieldValue, fieldId, addToPlaylist,
                library = std::make_shared<api::Library>(std::move(*library))]
            (ListOverlay*, IScrollAdapterPtr adapter, size_t index) {

                if (!token.IsCurrent() || index >= adapter->GetEntryCount()) {
                    return;
                }

                lastCategoryOverlayIndex = index;
                windowutil::ExtendMenuSelectionTimeout();
                try {
                    openCategoryTracks(musikcore, *library, fieldColumn, fieldValue, fieldId,
                        [&musikcore, token, index, addToPlaylist](mc_result status, api::TrackList result, std::string_view) {

                            if (status != MC_OK || !token.IsCurrent()) {
                                return;
                            }

                            if (!index) {
                                if (addToPlaylist) {
                                    addToPlaylist(std::move(result));
                                }
                                else {
                                    PlaylistOverlays::ShowAddToPlaylistPicker(musikcore, token, std::move(result));
                                }
                                return;
                            }
                            auto handle = musikcore.GetPlayback();
                            constexpr mc_playback_track_action actions[] = {
                                MC_PLAYBACK_TRACK_PREPEND, MC_PLAYBACK_TRACK_APPEND, MC_PLAYBACK_TRACK_PLAY_NEXT
                            };
                            const auto action = index - 1;
                            if (action < std::size(actions)) {
                                ShowQueueError(handle, handle.InsertResult(result, actions[action]));
                            }
                            else if (result.Size()) {
                                ShowQueueError(handle, handle.HotSwapQueue(result, 0));
                            }
                        });
                }
                catch (const api::Error& error) {
                    musik::core::api::WriteLog(MC_LOG_ERROR, "PlayQueueOverlays", error.what());
                }
            });

    cursespp::App::Overlays().Push(dialog);
}

void PlayQueueOverlays::ShowAlbumDividerOverlay(
    IMessageQueue& messageQueue, api::Context& musikcore, AsyncCallbackScope::Token token,
    api::TrackRef firstTrack, AddToPlaylistCallback addToPlaylist)
{
    auto adapter = std::make_shared<Adapter>();
    adapter->AddEntry(_TSTR("playqueue_overlay_album_jump_to"));
    adapter->AddEntry(_TSTR("playqueue_overlay_artist_jump_to"));
    adapter->AddEntry(_TSTR("playqueue_overlay_genre_jump_to"));
    adapter->AddEntry(_TSTR("playqueue_overlay_album_play"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_playlist"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_start_of_queue"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_to_end_in_queue"));
    adapter->AddEntry(_TSTR("playqueue_overlay_add_as_next_in_queue"));
    adapter->SetSelectable(true);

    auto dialog = std::make_shared<ListOverlay>();

    dialog->SetAdapter(adapter)
        .SetTitle(_TSTR("playqueue_overlay_album_header_actions_title"))
        .SetWidth(_DIMEN("playqueue_album_header_overlay_width", defaultOverlayWidth))
        .SetSelectedIndex(0)
        .SetItemSelectedCallback(
            [&musikcore, token, &messageQueue, firstTrack = std::make_shared<api::TrackRef>(std::move(firstTrack)),
                addToPlaylist](ListOverlay*, IScrollAdapterPtr adapter, size_t index) {
                if (!token.IsCurrent() || index >= adapter->GetEntryCount()) {
                    return;
                }

                constexpr size_t PlayAlbum = 3;
                constexpr size_t AddToPlaylist = 4;
                constexpr size_t FirstQueueInsert = 5;
                try {
                    if (index < PlayAlbum) {
                        handleJumpTo(musikcore, *firstTrack, token, index, messageQueue);
                        return;
                    }

                    readCategoryId(musikcore, *firstTrack, token, MC_TRACK_FIELD_ALBUM_ID,
                        [&musikcore, firstTrack, token, index, addToPlaylist](int64_t albumId) {
                            firstTrack->GetLibrary().OpenCategory(musikcore, MC_TRACK_FIELD_ALBUM, albumId,
                                MC_TRACK_SEARCH_ALBUM,
                                [&musikcore, token, index, addToPlaylist](mc_result status, api::TrackList result, std::string_view) {
                                    if (status != MC_OK || !token.IsCurrent() || !result.Size()) {
                                        return;
                                    }

                                    if (index == AddToPlaylist) {
                                        if (addToPlaylist) {
                                            addToPlaylist(std::move(result));
                                        }
                                        else {
                                            PlaylistOverlays::ShowAddToPlaylistPicker(musikcore, token, std::move(result));
                                        }
                                        return;
                                    }
                                    /* Playback validates the result's library again before editing the queue. */
                                    auto playback = musikcore.GetPlayback();
                                    if (index == PlayAlbum) {
                                        ShowQueueError(playback, playback.Play(result, 0));
                                    }
                                    else {
                                        constexpr mc_playback_track_action actions[] = {
                                            MC_PLAYBACK_TRACK_PREPEND, MC_PLAYBACK_TRACK_APPEND, MC_PLAYBACK_TRACK_PLAY_NEXT
                                        };
                                        ShowQueueError(playback, playback.InsertResult(result, actions[index - FirstQueueInsert]));
                                    }
                                });
                        });
                }
                catch (const api::Error& error) {
                    musik::core::api::WriteLog(MC_LOG_ERROR, "PlayQueueOverlays", error.what());
                }
            });

    cursespp::App::Overlays().Push(dialog);
}
