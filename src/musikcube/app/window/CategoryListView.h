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

#include <app/util/AsyncCallbackScope.h>
#include <cursespp/ListWindow.h>
#include <cursespp/ScrollAdapterBase.h>
#include <musikcore/context.hpp>
#include <musikcore/library.hpp>
#include <musikcore/playback.hpp>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace musik { namespace cube {
    class CategoryListView : public cursespp::ListWindow {
    public:
        using AddToPlaylist = std::function<void(core::api::TrackList)>;
        using PlaylistSelectionGuard = std::function<bool(int64_t)>;

        /* implemented by CategoryListView.cpp */
        CategoryListView(core::api::Context& musikcore, const std::string& fieldName);
        ~CategoryListView() override;

        void OnVisibilityChanged(bool visible) override;
        void OnParentVisibilityChanged(bool visible) override;
        void SetFieldName(const std::string& fieldName);
        void RequeryWithField(const std::string& fieldName, const std::string& filter = "",
            int64_t selectAfterQuery = -1);
        void Requery(mc_track_search_mode matchType, const std::string& filter = "", int64_t selectAfterQuery = -1);
        void Requery(const std::string& filter, int64_t selectAfterQuery = -1);
        void Requery(int64_t selectAfterQuery = -1);
        void CancelQuery();
        void Reset();
        int64_t GetSelectedId();
        bool KeyPress(const std::string& key) override;

        /* implemented by CategoryListViewPlaylists.cpp */
        void RefreshPlaylists();
        bool SetSelectedIndex(size_t index) override;
        void FilterPlaylists(const std::string& filter);
        const core::api::PlaylistEntry* SelectedPlaylist();

        /* inline */
        std::string GetFieldName() const { return this->fieldName; }
        bool Loading() const { return this->activeQuery != 0; }
        bool ListingFailed() const { return this->listingFailed; }

        void SetAddToPlaylistCallback(AddToPlaylist callback) {
            this->addToPlaylist = std::move(callback);
        }
        void SetPlaylistSelectionGuard(PlaylistSelectionGuard guard) {
            this->selectionGuard = std::move(guard);
        }

    protected:
        /* implemented by CategoryListView.cpp */
        bool OnEntryContextMenu(size_t index) override;
        cursespp::IScrollAdapter& GetScrollAdapter() override;

        /* implemented by CategoryListViewPlaylists.cpp */
        void OnSelectionChanged(size_t newIndex, size_t oldIndex) override;

    private:
        class Adapter : public cursespp::ScrollAdapterBase {
        public:
            explicit Adapter(CategoryListView& parent) : parent(parent) {}

            /* implemented by CategoryListView.cpp */
            size_t GetEntryCount() override;
            EntryPtr GetEntry(cursespp::ScrollableWindow* window, size_t index) override;

        private:
            CategoryListView& parent;
        };

        /* implemented by CategoryListView.cpp */
        void RequeryWithField(mc_track_search_mode matchType, const std::string& fieldName,
            const std::string& filter, int64_t selectAfterQuery);
        void ReadCategoryPage(std::shared_ptr<std::vector<core::api::CategoryEntry>> categories);
        void ApplyCategories(std::vector<core::api::CategoryEntry> categories);
        std::string GetSelectedValue();
        void ClearPlayingCategory();
        void RefreshPlayingCategory();
        bool IsPlayingCategory(const core::api::CategoryEntry& entry) const;
        void ScrollToPlaying();
        void ShowContextMenu();

        /* implemented by CategoryListViewPlaylists.cpp */
        void ReadPlaylists();
        void UpdateVisiblePlaylists();
        const core::api::PlaylistEntry* PlaylistAt(size_t index) const;

        /* inline */
        bool ShowingPlaylists() const { return this->fieldName == MC_LIBRARY_CATEGORY_PLAYLISTS; }

        core::api::Context& musikcore;
        core::api::Playback playback;
        core::api::Listener queueListener;
        Adapter adapter;
        AddToPlaylist addToPlaylist;

        AsyncCallbackScope categoryWork;
        mc_request_id activeQuery = 0;
        std::string fieldName;
        std::string fieldIdColumn;
        std::string filter;
        mc_track_search_mode matchType { MC_TRACK_SEARCH_SUBSTRING };
        int64_t selectAfterQuery = -1;
        std::vector<core::api::CategoryEntry> metadata;

        AsyncCallbackScope playingWork;
        mc_request_id playingQuery = 0;
        std::optional<int64_t> playingCategoryId;
        std::string playingCategoryName;

        PlaylistSelectionGuard selectionGuard;
        std::vector<core::api::PlaylistEntry> playlists;
        std::vector<size_t> visiblePlaylists;
        bool listingFailed = false;
    };
} }
