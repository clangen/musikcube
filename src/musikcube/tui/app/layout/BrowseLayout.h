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

#pragma once

#include <cursespp/LayoutBase.h>
#include <cursespp/ShortcutsWindow.h>
#include <cursespp/TextInput.h>

#include <app/window/CategoryListView.h>
#include <app/util/Hotkeys.h>
#include <app/window/TrackListView.h>
#include <app/util/LayoutSettings.h>
#include <musikcore/settings.hpp>

#include <sigslot/sigslot.h>

#include <functional>
#include <optional>

namespace musik {
    namespace cube {
        class BrowseLayout :
            public cursespp::LayoutBase,
            public sigslot::has_slots<>
        {
            public:
                DELETE_CLASS_DEFAULTS(BrowseLayout)

                using HeaderClickHandler = std::function<void()>;

                /* implemented by BrowseLayout.cpp */
                explicit BrowseLayout(musik::core::api::Context& context);
                virtual ~BrowseLayout();

                void LoadLayoutSettings(const LayoutSettings::Browse& settings);
                LayoutSettings::Browse GetLayoutSettings() const;
                void OnIndexerProgress(int count);
                void ProcessMessage(musik::core::runtime::IMessage& message) override;
                void PlayFromTop();
                void SetOnHeaderClicked(HeaderClickHandler handler);
                bool KeyPress(const std::string& key) override;

                /* implemented by BrowseLayoutNavigation.cpp */
                void SwitchCategory(const std::string& fieldName);
                void ScrollTo(const std::string& fieldType, int64_t fieldId);

                /* implemented by BrowseLayoutPlaylists.cpp */
                void OnPlaylistChanged(const mc_playlist_event* event = nullptr);
                void JumpToPlaylist(int64_t id);
                void ConfirmPendingPlaylistEdits(std::function<void()> next);

                /* inline */
                void CancelTrackRequests() {
                    this->pendingPlaylistActions.reset();
                    this->playlistWork.Invalidate();
                    this->categoryList->CancelQuery();
                    this->trackList->CancelTrackRequests();
                }
                void SetAddToPlaylistCallback(TrackListView::AddToPlaylist callback) {
                    this->categoryList->SetAddToPlaylistCallback(callback);
                    this->trackList->SetAddToPlaylistCallback(std::move(callback));
                }

            protected:
                /* implemented by BrowseLayout.cpp */
                void OnLayout() override;

            private:
                enum class ManualEdit { Clean, Modified, Conflict, Saving };

                /* implemented by BrowseLayout.cpp */
                void InitializeWindows();
                void OnWindowMouseEvent(
                    cursespp::Window* window, const cursespp::IMouseHandler::Event* mouseEvent);

                /* implemented by BrowseLayoutNavigation.cpp */
                void UpdateCategoryTitle();
                void RefreshCategories();
                void ToggleCategoryFilter();
                void OnCategoryFilterChanged(cursespp::TextInput* sender, std::string value);
                void OnCategoryFilterEnterPressed(cursespp::TextInput* sender);
                void ApplyCategoryFilter();
                void OnCategoryViewSelectionChanged(cursespp::ListWindow* view, size_t newIndex, size_t oldIndex);
                void OnListInvalidated(cursespp::ListWindow* view, size_t selectedIndex);
                void RequeryTrackList(bool refresh = false);
                void ShowTrackSortOverlay();

                /* implemented by BrowseLayoutPlaylists.cpp */
                bool IsPlaylist();
                bool CanEditTracks() const;
                void SetManualEdit(ManualEdit state);
                void UpdatePlaylistHint();
                bool CanSelectPlaylist(int64_t id);
                bool ProcessPlaylistOperation(const std::string& key);
                void ShowPlaylistActions();
                void PlaylistCommand(Hotkeys::Id command);
                void CopyPlaylist(int64_t id, std::shared_ptr<const core::api::Library> target);
                bool ProcessEditOperation(const std::string& key);
                void FinishManualEdit(const std::function<void()>& next);
                void SaveManual(std::function<void()> next);

                /* inline */
                bool PlaylistModified() const { return this->manualEdit != ManualEdit::Clean; }

                ManualEdit manualEdit { ManualEdit::Clean };
                std::optional<int64_t> pendingPlaylistActions;
                bool showCategoryListFilter{ false };
                std::string currentFilter;
                musik::core::api::Context& musikcore;
                AsyncCallbackScope playlistWork;
                musik::core::api::Settings prefs { MC_SETTINGS_APPLICATION };
                std::shared_ptr<CategoryListView> categoryList;
                std::shared_ptr<cursespp::TextInput> categoryListFilter;
                std::shared_ptr<TrackListView> trackList;
                std::shared_ptr<cursespp::ShortcutsWindow> playlistShortcuts;
                HeaderClickHandler categoryListHeaderClickHandler;
        };
    }
}
