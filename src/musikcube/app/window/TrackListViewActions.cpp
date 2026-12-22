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
#include <app/overlay/PlayQueueOverlays.h>
#include <app/overlay/TrackOverlays.h>
#include <app/util/Hotkeys.h>
#include <app/util/Locale.h>
#include <cursespp/App.h>
#include <cursespp/ToastOverlay.h>
#include <musikcore/log.hpp>

using namespace cursespp;
using namespace musik::core;
using namespace musik::cube;

namespace {
    constexpr int queueNoticeMs = 2000;
}

bool TrackListView::HandleShortcut(const std::string& key) {
    if (Hotkeys::Is(Hotkeys::ContextMenu, key)) {
        this->ShowContextMenu();
    }
    else if (Hotkeys::Is(Hotkeys::NavigateJumpToPlaying, key)) {
        this->ScrollToPlaying();
    }
    else if (Hotkeys::Is(Hotkeys::PlayQueueHotSwap, key)) {
        this->HotSwapQueue();
    }
    else if (Hotkeys::Is(Hotkeys::TrackListRateTrack, key)) {
        this->ShowRatingOverlay();
    }
    else if (Hotkeys::Is(Hotkeys::TrackListNextGroup, key)) {
        if (const auto next = this->headers.Next(this->GetSelectedIndex())) {
            this->SelectRow(*next);
        }
    }
    else if (Hotkeys::Is(Hotkeys::TrackListPreviousGroup, key)) {
        this->SelectRow(this->headers.Previous(this->GetSelectedIndex()));
    }
    else if (Hotkeys::Is(Hotkeys::TrackListPlayFromTop, key)) {
        this->PlayRow(0);
    }
    else {
        return false;
    }
    return true;
}

void TrackListView::HotSwapQueue() {
    const auto selected = this->GetSelectedIndex();
    if (!this->resultWindow || this->headers.IsHeader(selected)) {
        return;
    }

    /* now playing already shows the live queue. leave playback alone. */
    if (this->activateQueueRow) {
        if (selected == ListWindow::NO_SELECTION) {
            return;
        }
    }
    else {
        const auto row = this->IsFocused() ? this->GetSelectedTrackIndex() : 0;
        const auto status = this->apiPlayback.HotSwapQueue(this->resultWindow->Result(), row);
        if (status != MC_OK) {
            PlayQueueOverlays::ShowQueueError(this->apiPlayback, status);
            return;
        }
    }
    ToastOverlay::Show(_TSTR("tracklist_hot_swap_success_toast"), queueNoticeMs);
}

bool TrackListView::PlayRow(size_t row) {
    if (row >= this->TrackCount()) {
        return false;
    }
    if (this->activateQueueRow) {
        this->activateQueueRow(row);
        return true;
    }
    return this->apiPlayback.Play(this->resultWindow->Result(), row) == MC_OK;
}

bool TrackListView::OnEntryActivated(size_t index) {
    if (this->headers.IsHeader(this->GetSelectedIndex())) {
        this->ShowContextMenu();
    }
    else {
        this->PlayRow(this->GetSelectedTrackIndex());
    }
    return true;
}

bool TrackListView::OnEntryContextMenu(size_t index) {
    ListWindow::OnEntryContextMenu(index);
    this->ShowContextMenu();
    return true;
}

void TrackListView::ShowContextMenu() {
    this->ratingDialogWork.Invalidate();
    const auto row = this->GetSelectedTrackIndex();
    if (row == ListWindow::NO_SELECTION) {
        return;
    }
    if (!this->resultWindow->Result().Id(row)) {
        ToastOverlay::Show(_TSTR("playqueue_no_library"), queueNoticeMs);
        return;
    }
    if (this->headers.IsHeader(this->GetSelectedIndex())) {
        /* a confirmed album action can finish after the user opens the queue view. */
        PlayQueueOverlays::ShowAlbumDividerOverlay(MessageQueue(), this->musikcore,
            this->albumActionWork.CurrentToken(), this->resultWindow->Result().Ref(row), this->addToPlaylist);
    }
    else {
        PlayQueueOverlays::ShowAddTrackOverlay(MessageQueue(), this->musikcore, this->ResultToken(),
            this->resultWindow->Result().Ref(row), !this->activateQueueRow, this->addToPlaylist);
    }
}

void TrackListView::ShowRatingOverlay() {
    const auto selected = this->GetSelectedIndex();
    const auto row = this->GetSelectedTrackIndex();
    if (row == ListWindow::NO_SELECTION || this->headers.IsHeader(selected)) {
        return;
    }
    if (!this->Tracks()->Id(row)) {
        ToastOverlay::Show(_TSTR("playqueue_no_library"), queueNoticeMs);
        return;
    }

    auto track = std::make_shared<api::TrackRef>(this->Tracks()->Ref(row));
    const auto dialog = this->ratingDialogWork.Begin();
    auto loaded = this->resultActionWork.Wrap(
        [this, track, dialog, selected](mc_result status, api::TrackPage page, std::string_view) {
            /* a late read must not open a dialog over another view or prompt. */
            if (status != MC_OK || !page.Size() || !dialog.IsCurrent() || this->GetSelectedIndex() != selected ||
                !this->IsFocused() || !this->IsVisible() || !this->IsParentVisible() || App::Overlays().Top())
            {
                return;
            }

            /* opening the dialog changes focus. keep the confirmed action tied
            to the result and original track through the write. */
            const auto rating = static_cast<int>(page.Track(0).Rating().value_or(0));
            TrackOverlays::ShowRateTrackOverlay(rating, this->resultActionWork.Wrap([this, track](uint32_t value) {
                this->SaveRating(*track, value);
            }));
        });

    try {
        track->Read(this->musikcore, { MC_TRACK_FIELD_RATING }, std::move(loaded));
    }
    catch (const api::Error& error) {
        api::WriteLog(MC_LOG_ERROR, "TrackListView", error.what());
    }
}

void TrackListView::SaveRating(const api::TrackRef& track, uint32_t value) {
    try {
        track.SetRating(this->musikcore, value, this->resultActionWork.Wrap([this](mc_result status, std::string_view) {
            if (status == MC_OK) {
                this->InvalidateData();
            }
        }));
    }
    catch (const api::Error& error) {
        api::WriteLog(MC_LOG_ERROR, "TrackListView", error.what());
    }
}
