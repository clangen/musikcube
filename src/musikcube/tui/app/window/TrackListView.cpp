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
#include <musikcore/log.hpp>

using namespace cursespp;
using namespace musik::core;
using namespace musik::cube;
using namespace std::chrono;

namespace {
    /* let the user browse for a minute before following playback again. */
    constexpr auto autoScrollCooldown = milliseconds(minutes(1));
}

TrackListView::TrackListView(api::Context& context, PlayingIndex playingIndex)
: ListWindow(nullptr)
, musikcore(context)
, apiPlayback(context.GetPlayback())
, lastChanged(steady_clock::now())
, trackQuery(context,
    [this] { this->Debounce(RetryTrackRequestMessage, 0, 0, kTrackPageRetryMs); },
    [this](const TrackQuery& query, mc_result status, api::TrackList result, std::string_view error) {
        this->OnQueryResult(query, status, std::move(result), error);
    })
, adapter(*this)
, playingIndex(std::move(playingIndex))
, renderer(TrackRowRenderers::Get(TrackRowRenderers::Type::AlbumSort))
{
    /* now playing observes the queue in its layout. let it update the
    displayed snapshot before we read the playing index. */
    if (!this->playingIndex) {
        this->queueListener = this->apiPlayback.RegisterQueueListener([this](const mc_play_queue_event&) {
            this->RefreshPlayingTrack();
        });
    }
}

TrackListView::~TrackListView() {
    this->queueListener.UnregisterListener();
    this->CancelTrackRequests();
}

void TrackListView::OnParentVisibilityChanged(bool visible) {
    ListWindow::OnParentVisibilityChanged(visible);
    this->UpdateVisibility(this->IsVisible());
}

void TrackListView::OnVisibilityChanged(bool visible) {
    ListWindow::OnVisibilityChanged(visible);
    this->UpdateVisibility(visible);
}

void TrackListView::UpdateVisibility(bool visible) {
    if (!visible) {
        this->ratingDialogWork.Invalidate();
        this->UpdatePagePolling(false);
    }
    else if (this->resultWindow) {
        this->Post(LoadTrackPageMessage);
    }
}

void TrackListView::OnSelectionChanged(size_t newIndex, size_t oldIndex) {
    ListWindow::OnSelectionChanged(newIndex, oldIndex);
    this->ratingDialogWork.Invalidate();
}

void TrackListView::OnFocusChanged(bool focused) {
    ListWindow::OnFocusChanged(focused);
    this->FocusChanged();
    if (!focused) {
        this->ratingDialogWork.Invalidate();
    }
}

void TrackListView::ProcessMessage(runtime::IMessage& message) {
    switch (message.Type()) {
        case ShowTrackSkeletonMessage:
            if (this->resultWindow && this->resultWindow->Pending() && this->IsVisible()) {
                this->Redraw();
            }
            break;

        case LoadTrackPageMessage:
            this->LoadTrackPage();
            break;

        case RetryTrackRequestMessage:
            this->trackQuery.TrySubmit();
            break;

        case ScrollToPlayingMessage:
            this->ScrollToPlaying();
            break;

        default:
            ListWindow::ProcessMessage(message);
            break;
    }
}

bool TrackListView::KeyPress(const std::string& key) {
    if (!this->HandleShortcut(key) && !ListWindow::KeyPress(key)) {
        return false;
    }
    this->lastChanged = steady_clock::now();
    this->Debounce(ScrollToPlayingMessage, 0, 0, autoScrollCooldown.count());
    return true;
}

size_t TrackListView::GetSelectedTrackIndex() {
    const auto row = this->GetSelectedIndex();
    return row == ListWindow::NO_SELECTION ? row : this->headers.TrackForRow(row);
}

void TrackListView::SelectTrack(size_t index) {
    this->SelectRow(this->headers.RowForTrack(index));
}

void TrackListView::SelectRow(size_t row) {
    this->SetSelectedIndex(row);
    if (!this->IsEntryVisible(row)) {
        this->ScrollTo(row);
    }
}

void TrackListView::ScrollToPlaying() {
    if (this->playingIndex) {
        const auto index = this->playingIndex();
        if (index < this->TrackCount()) {
            this->SelectTrack(index);
        }
        return;
    }
    const auto* tracks = this->Tracks();
    if (!this->playingId || !tracks) {
        return;
    }
    const auto count = tracks->Size();
    for (size_t i = 0; i < count; ++i) {
        if (tracks->Id(i) == *this->playingId) {
            this->SelectTrack(i);
            return;
        }
    }
}

std::optional<int64_t> TrackListView::PlayingId() const {
    if (this->playingIndex || !this->resultWindow || !this->resultWindow->Result().Size()) {
        return {};
    }
    try {
        const auto track = this->apiPlayback.CurrentTrack();
        if (track && track->GetLibrary().SameLibrary(this->resultWindow->Result().Ref(0).GetLibrary())) {
            return track->Id();
        }
    }
    catch (const api::Error& error) {
        /* a server can provide display rows without a usable library. */
        if (error.Result() != MC_ERROR_NOT_FOUND) {
            api::WriteLog(MC_LOG_ERROR, "TrackListView", error.what());
        }
    }
    return {};
}

void TrackListView::RefreshPlayingTrack() {
    if (this->playingIndex) {
        this->Redraw();
    }
    else {
        const auto id = this->PlayingId();
        if (id == this->playingId) {
            return;
        }
        this->playingId = id;
        this->OnAdapterChanged();
    }

    if (steady_clock::now() - this->lastChanged >= autoScrollCooldown) {
        this->ScrollToPlaying();
    }
}
