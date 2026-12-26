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
#include "TrackListView.h"
#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <musikcore/log.hpp>

using namespace cursespp;
using namespace musik::core;
using namespace musik::cube;

namespace {
    constexpr int kRemoteSkeletonDelayMs = 50;
    constexpr size_t kTrackPageSize = MC_TRACK_QUERY_DEFAULT_LIMIT;
    /* allow a maximum-sized viewport to start partway through a page and still prefetch. */
    constexpr size_t kTrackPageCapacity = (MC_TRACK_QUERY_MAX_LIMIT + kTrackPageSize - 1) / kTrackPageSize + 2;
}

void TrackListView::OnQueryResult(
    const TrackQuery& query, mc_result status, api::TrackList result, std::string_view error)
{
    const bool playlist = std::holds_alternative<PlaylistTracks>(query.source);
    if (status == MC_OK) {
        if (playlist) {
            this->SetFrameTitle(_TSTR(result.Size() ? "playlist_order" : "playlist_no_tracks"));
        }
        this->InstallTrackList(std::move(result), query.source);
    }
    else if (status != MC_ERROR_CANCELLED) {
        if (playlist) {
            this->Reset();
            this->SetFrameTitle(_TSTR("playlist_open_failed"));
        }
        api::WriteLog(MC_LOG_ERROR, "TrackListView", error);
    }
    if (playlist) {
        this->OnInvalidated();
    }
}

void TrackListView::CancelTrackRequest() {
    this->Remove(RetryTrackRequestMessage);
    this->trackQuery.Clear();
    this->resultActionWork.Invalidate();
}

void TrackListView::CancelTrackRequests() {
    this->albumActionWork.Invalidate();
    this->CancelTrackRequest();
    if (this->resultWindow) {
        this->resultWindow->Clear();
    }
    this->UpdatePagePolling(false);
}

mc_request_id TrackListView::TrackQuery::Open(api::Context& context, api::TrackSearchCompletion completion) const {
    return std::visit(
        [&](const auto& source) {
            return source.Open(context, this->library, std::move(completion));
        },
        this->source);
}

const PlaylistTracks* TrackListView::CurrentPlaylist() const {
    const auto* source = std::get_if<TrackSource>(&this->lastQuery);
    return source ? std::get_if<PlaylistTracks>(source) : nullptr;
}

bool TrackListView::HasPlaylist(int64_t id) const {
    const auto* playlist = this->CurrentPlaylist();
    return playlist && playlist->id == id && this->resultWindow && !this->Loading();
}

void TrackListView::Show(TrackSource source) {
    if (const auto* pending = this->trackQuery.Pending()) {
        if (pending->source == source) {
            return;
        }
    }
    else if (const auto* previous = std::get_if<TrackSource>(&this->lastQuery)) {
        if (this->resultWindow && *previous == source) {
            return;
        }
    }
    this->Refresh(std::move(source));
}

void TrackListView::Refresh(TrackSource source) {
    const auto* previous = std::get_if<TrackSource>(&this->lastQuery);
    if (!previous || *previous != source) {
        this->Reset();
    }
    else {
        this->CancelTrackRequest();
    }

    if (std::holds_alternative<PlaylistTracks>(source) && !this->resultWindow) {
        this->SetFrameTitle(_TSTR("playlist_loading"));
    }

    /* keep retries bound to the library selected when the query was made. */
    try {
        if (auto library = this->musikcore.GetLibrary()) {
            this->trackQuery.Replace({
                .source = std::move(source),
                .library = std::move(*library),
            });
        }
    }
    catch (const api::Error& error) {
        api::WriteLog(MC_LOG_ERROR, "TrackListView", error.what());
    }
}

void TrackListView::SetEditedTrackIds(const std::vector<int64_t>& ids, size_t selectedTrack) {
    this->CancelTrackRequest();
    if (!this->TrackCount()) {
        this->Reset();
        return;
    }
    const auto trackLibrary = this->resultWindow->Result().Ref(0).GetLibrary();
    /* a draft has no occurrence IDs. the editor knows where the selected row moved. */
    this->InstallTrackList(trackLibrary.MakeTrackList(ids.data(), ids.size()), this->lastQuery, selectedTrack);
}

void TrackListView::SetTrackList(api::TrackList result) {
    this->CancelTrackRequest();
    this->InstallTrackList(std::move(result), std::monostate {});
}

void TrackListView::SetSearchResult(api::TrackList result, std::string filter) {
    this->CancelTrackRequest();
    this->InstallTrackList(std::move(result), std::move(filter));
}

int64_t TrackListView::FindPlaylistSelection(const PlaylistTracks& playlist) {
    const auto selected = this->GetSelectedTrackIndex();
    if (selected >= this->TrackCount()) {
        return 0;
    }
    return playlist.SelectionId(*this->Tracks(), selected);
}

void TrackListView::InstallTrackList(api::TrackList result, QueryKey key, std::optional<size_t> selectedTrack) {
    this->ratingDialogWork.Invalidate();
    this->resultActionWork.Invalidate();

    const bool preserveSelection = this->TrackCount() && key == this->lastQuery;
    const auto* playlist = preserveSelection && !selectedTrack ? this->CurrentPlaylist() : nullptr;
    const auto selectedId = playlist ? this->FindPlaylistSelection(*playlist) : 0;

    /* look for the previous selection while collecting album headers. */
    AlbumHeaders headers;
    const auto count = result.Size();
    for (size_t row = 0; row < count; ++row) {
        if (result.StartsAlbum(row)) {
            headers.Append(row);
        }
        if (selectedId && !selectedTrack && playlist->SelectionId(result, row) == selectedId) {
            selectedTrack = row;
        }
    }

    /* if the selected entry disappeared, stay at the nearest remaining position. */
    if (selectedId && !selectedTrack) {
        selectedTrack = this->GetSelectedTrackIndex();
    }

    this->ReplaceResultWindow(std::move(result));
    this->playingId = this->PlayingId();
    this->headers = std::move(headers);
    this->lastQuery = std::move(key);
    this->OnAdapterChanged();

    if (selectedTrack && count) {
        this->SelectTrack(std::min(*selectedTrack, count - 1));
    }
    else if (!preserveSelection) {
        this->ScrollToTop();
        this->SetSelectedIndex(this->headers.RowForTrack(0));
    }

    /* the final viewport is known now. submit its async read in this dispatch. */
    this->Remove(LoadTrackPageMessage);
    this->LoadTrackPage();
}

void TrackListView::ReplaceResultWindow(api::TrackList result) {
    this->UpdatePagePolling(false);
    this->remoteRows = this->musikcore.GetLibraryStatus().kind == MC_LIBRARY_REMOTE;
    this->DelayRemoteSkeleton();

    const api::TrackListWindow::Options options {
        .capacity = kTrackPageCapacity,
        .prefetch = 1,
    };
    this->resultWindow = std::make_unique<api::TrackListWindow>(
        this->musikcore, std::move(result),
        std::vector<std::string> { MC_TRACK_FIELD_ID, MC_TRACK_FIELD_TITLE, MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_ALBUM,
            MC_TRACK_FIELD_DURATION, MC_TRACK_FIELD_TRACK, MC_TRACK_FIELD_RATING, MC_TRACK_FIELD_FILENAME },
        [this](size_t offset, size_t count, mc_result status) {
            this->UpdatePagePolling(this->resultWindow->Pending() && this->IsParentVisible());
            if (this->resultWindow->IntersectsViewport(offset, count)) {
                this->Redraw();
            }
            this->HandlePageStatus(status);
        },
        options);
}

std::vector<int64_t> TrackListView::TrackIds() const {
    std::vector<int64_t> ids;
    if (this->resultWindow) {
        const auto& result = this->resultWindow->Result();
        ids.reserve(result.Size());
        for (size_t row = 0; row < result.Size(); ++row) {
            ids.push_back(result.Id(row));
        }
    }
    return ids;
}

void TrackListView::Reset() {
    this->CancelTrackRequest();
    this->UpdatePagePolling(false);
    this->resultWindow.reset();
    this->Remove(ShowTrackSkeletonMessage);
    this->headers = {};
    this->OnAdapterChanged();
}

void TrackListView::InvalidateData() {
    if (this->resultWindow) {
        this->DelayRemoteSkeleton();
        this->resultWindow->Clear();
        this->Post(LoadTrackPageMessage);
    }
    this->OnAdapterChanged();
}

size_t TrackListView::TrackCount() const noexcept {
    return this->resultWindow ? this->resultWindow->Result().Size() : 0;
}

void TrackListView::SetViewport(size_t firstRow, size_t count) {
    if (!this->resultWindow || !count) {
        return;
    }

    /* the viewport includes album headings. request the tracks those headings describe. */
    const auto update = this->resultWindow->SetViewport(
        this->headers.TrackForRow(firstRow), this->headers.TrackForRow(firstRow + count - 1), kTrackPageSize);
    if (update == api::TrackListWindow::ViewportUpdate::Changed) {
        this->UpdatePagePolling(this->IsParentVisible());
        this->Post(LoadTrackPageMessage);
    }
}

void TrackListView::UpdatePagePolling(bool pending) {
    App::Instance().SetInputPolling(*this, pending && this->IsVisible() && this->IsParentVisible());
}

void TrackListView::HandlePageStatus(mc_result status) {
    if (status == MC_ERROR_BUSY || status == MC_ERROR_QUEUE_FULL) {
        this->Debounce(LoadTrackPageMessage, 0, 0, kTrackPageRetryMs);
    }
    else if (status != MC_OK && status != MC_ERROR_CANCELLED) {
        musik::core::api::WriteLog(MC_LOG_ERROR, "TrackListView", api::Error(status).what());
    }
}

void TrackListView::DelayRemoteSkeleton() {
    if (this->remoteRows) {
        /* fetch immediately and leave short remote misses blank. */
        this->skeletonAfter = std::chrono::steady_clock::now() + std::chrono::milliseconds(kRemoteSkeletonDelayMs);
        this->Debounce(ShowTrackSkeletonMessage, 0, 0, kRemoteSkeletonDelayMs);
    }
    else {
        this->Remove(ShowTrackSkeletonMessage);
        this->skeletonAfter = {};
    }
}

void TrackListView::LoadTrackPage() {
    if (!this->resultWindow || !this->IsVisible() || !this->IsParentVisible()) {
        return;
    }
    const auto status = this->resultWindow->Load();
    this->UpdatePagePolling(this->resultWindow->Pending());
    this->HandlePageStatus(status);
}
