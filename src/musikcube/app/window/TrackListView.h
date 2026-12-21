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

#include "AlbumHeaders.h"
#include <app/util/AsyncCallbackScope.h>
#include <app/util/LatestRequest.h>
#include <app/util/TrackRowRenderers.h>
#include <app/util/TrackSource.h>
#include <cursespp/Colors.h>
#include <cursespp/ListWindow.h>
#include <cursespp/ScrollAdapterBase.h>
#include <musikcore/message.hpp>
#include <musikcore/playback.hpp>
#include <musikcore/track-list-window.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace musik { namespace cube {
    class TrackListView : public cursespp::ListWindow {
    public:
        using AddToPlaylist = std::function<void(core::api::TrackList)>;
        using RowDecorator = std::function<cursespp::Color(size_t)>;
        using ListWindow::Show;

        /* implemented by TrackListView.cpp */
        TrackListView(core::api::Context& context, RowDecorator decorator = {});
        ~TrackListView() override;

        void OnParentVisibilityChanged(bool visible) override;
        void ProcessMessage(core::runtime::IMessage& message) override;
        bool KeyPress(const std::string& key) override;
        size_t GetSelectedTrackIndex();

        /* implemented by TrackListViewActions.cpp */
        bool PlayRow(size_t row);

        /* implemented by TrackListViewResults.cpp */
        void CancelTrackRequests();
        bool Loading() const { return this->trackQuery.Pending() != nullptr; }
        bool HasPlaylist(int64_t id) const;
        void Show(TrackSource source);
        void Refresh(TrackSource source);
        void SetEditedTrackIds(const std::vector<int64_t>& ids, size_t selectedTrack);
        void SetTrackList(core::api::TrackList result);
        void SetSearchResult(core::api::TrackList result, std::string filter);
        std::vector<int64_t> TrackIds() const;
        void Reset();
        size_t TrackCount() const noexcept;

        /* implemented by TrackListViewRows.cpp */
        void SetTrackNumType(TrackRowRenderers::TrackNumType type);
        void SetRowRenderer(TrackRowRenderers::Renderer renderer);

        /* inline */
        void SetAddToPlaylistCallback(AddToPlaylist callback) {
            this->addToPlaylist = std::move(callback);
        }
        void SetQueueActivationCallback(std::function<void(size_t)> callback) {
            this->activateQueueRow = std::move(callback);
        }
        const core::api::TrackList* Tracks() const noexcept {
            return this->resultWindow ? &this->resultWindow->Result() : nullptr;
        }

        /* a prompt can outlive the displayed result, even when the playlist ID
        stays the same. check this token before acting on the borrowed list. */
        AsyncCallbackScope::Token ResultToken() const { return this->resultActionWork.CurrentToken(); }

        sigslot::signal0<> FocusChanged;

    protected:
        /* implemented by TrackListView.cpp */
        void OnVisibilityChanged(bool visible) override;
        void OnSelectionChanged(size_t newIndex, size_t oldIndex) override;
        void OnFocusChanged(bool focused) override;

        /* implemented by TrackListViewActions.cpp */
        bool OnEntryActivated(size_t index) override;
        bool OnEntryContextMenu(size_t index) override;

        /* implemented by TrackListViewRows.cpp */
        cursespp::IScrollAdapter& GetScrollAdapter() noexcept override;

    private:
        enum MessageType {
            ScrollToPlayingMessage = 1003,
            LoadTrackPageMessage = 1004,
            RetryTrackRequestMessage = 1005,
            ShowTrackSkeletonMessage = 1006
        };

        using QueryKey = std::variant<std::monostate, TrackSource, std::string>;

        struct TrackQuery {
            TrackSource source;
            core::api::Library library;

            /* implemented by TrackListViewResults.cpp */
            mc_request_id Open(core::api::Context& context, core::api::TrackSearchCompletion completion) const;
        };

        class Adapter : public cursespp::ScrollAdapterBase {
        public:
            explicit Adapter(TrackListView& parent) : parent(parent) {}

            /* implemented by TrackListViewRows.cpp */
            size_t GetEntryCount() noexcept override;
            void DrawPage(cursespp::ScrollableWindow* window, size_t index, ScrollPosition& result) override;
            EntryPtr GetEntry(cursespp::ScrollableWindow* window, size_t index) override;

        private:
            /* implemented by TrackListViewRows.cpp */
            EntryPtr AlbumRow(size_t track, bool selected, bool showSkeleton);
            cursespp::Color TrackColor(size_t track, int64_t id, bool selected) const;
            EntryPtr TrackRow(size_t row, size_t track, bool selected, bool showSkeleton);

            TrackListView& parent;
        };

        /* implemented by TrackListView.cpp */
        void UpdateVisibility(bool visible);
        void SelectTrack(size_t index);
        void SelectRow(size_t row);
        void ScrollToPlaying();
        std::optional<int64_t> PlayingId() const;
        void RefreshPlayingTrack();

        /* implemented by TrackListViewActions.cpp */
        bool HandleShortcut(const std::string& key);
        void HotSwapQueue();
        void ShowContextMenu();
        void ShowRatingOverlay();
        void SaveRating(const core::api::TrackRef& track, uint32_t value);

        /* implemented by TrackListViewResults.cpp */
        void OnQueryResult(const TrackQuery& query, mc_result status, core::api::TrackList result,
            std::string_view error);
        void CancelTrackRequest();
        const PlaylistTracks* CurrentPlaylist() const;
        int64_t FindPlaylistSelection(const PlaylistTracks& playlist);
        void InstallTrackList(core::api::TrackList result, QueryKey key,
            std::optional<size_t> selectedTrack = std::nullopt);
        void ReplaceResultWindow(core::api::TrackList result);
        void InvalidateData();
        void SetViewport(size_t firstRow, size_t count);
        void UpdatePagePolling(bool pending);
        void HandlePageStatus(mc_result status);
        void DelayRemoteSkeleton();
        void LoadTrackPage();

        static constexpr int kTrackPageRetryMs = 25;

        core::api::Context& musikcore;
        core::api::Playback apiPlayback;
        core::api::Listener queueListener;
        std::optional<int64_t> playingId;
        std::chrono::steady_clock::time_point lastChanged;

        std::unique_ptr<core::api::TrackListWindow> resultWindow;
        LatestRequest<TrackQuery, core::api::TrackList> trackQuery;
        QueryKey lastQuery {};
        AlbumHeaders headers;
        Adapter adapter;
        RowDecorator decorator;
        TrackRowRenderers::Renderer renderer;
        TrackRowRenderers::TrackNumType trackNumType { TrackRowRenderers::TrackNumType::Metadata };
        size_t skeletonScrollIndex = 0;
        int skeletonViewportHeight = 0;
        bool remoteRows = false;
        std::chrono::steady_clock::time_point skeletonAfter {};

        AddToPlaylist addToPlaylist;
        std::function<void(size_t)> activateQueueRow;
        AsyncCallbackScope resultActionWork;
        AsyncCallbackScope albumActionWork;
        AsyncCallbackScope ratingDialogWork;
    };
} }
