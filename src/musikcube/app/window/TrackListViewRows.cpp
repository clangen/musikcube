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
#include <cursespp/SingleLineEntry.h>
#include <cursespp/Text.h>
#include <musikcore/common/Duration.h>
#include <stdexcept>

using namespace cursespp;
using namespace musik::cube;

void TrackListView::SetTrackNumType(TrackRowRenderers::TrackNumType type) {
    if (this->trackNumType != type) {
        this->trackNumType = type;
        this->OnAdapterChanged();
    }
}

void TrackListView::SetRowRenderer(TrackRowRenderers::Renderer renderer) {
    if (!renderer) {
        throw std::runtime_error("invalid Renderer supplied to TrackListView::SetRowRenderer");
    }
    this->renderer = renderer;
}

IScrollAdapter& TrackListView::GetScrollAdapter() noexcept {
    return this->adapter;
}

size_t TrackListView::Adapter::GetEntryCount() noexcept {
    return this->parent.TrackCount() + this->parent.headers.Count();
}

void TrackListView::Adapter::DrawPage(ScrollableWindow* window, size_t index, ScrollPosition& result) {
    const int height = this->parent.GetContentHeight();
    if (this->parent.remoteRows &&
        (this->parent.skeletonScrollIndex != index || this->parent.skeletonViewportHeight != height))
    {
        this->parent.skeletonScrollIndex = index;
        this->parent.skeletonViewportHeight = height;
        this->parent.DelayRemoteSkeleton();
    }

    ScrollAdapterBase::DrawPage(window, index, result);
    this->parent.SetViewport(result.firstVisibleEntryIndex, result.visibleEntryCount);
}

IScrollAdapter::EntryPtr TrackListView::Adapter::GetEntry(ScrollableWindow*, size_t row) {
    const bool selected = row == this->parent.GetSelectedIndex();
    const auto track = this->parent.headers.TrackForRow(row);
    if (track >= this->parent.TrackCount()) {
        auto entry = std::make_shared<SingleLineEntry>("  -");
        entry->SetAttrs(selected ? Color::ListItemHighlighted : Color::Default);
        return entry;
    }

    const bool showSkeleton =
        !this->parent.remoteRows || std::chrono::steady_clock::now() >= this->parent.skeletonAfter;
    if (this->parent.headers.IsHeader(row)) {
        return this->AlbumRow(track, selected, showSkeleton);
    }
    return this->TrackRow(row, track, selected, showSkeleton);
}

IScrollAdapter::EntryPtr TrackListView::Adapter::AlbumRow(size_t index, bool selected, bool showSkeleton) {
    const auto track = this->parent.resultWindow->CachedTrack(index);
    const bool loaded = track && track->Value(MC_TRACK_FIELD_ID).data();
    if (!loaded && !showSkeleton) {
        return std::make_shared<SingleLineEntry>("");
    }

    std::string album = loaded ? std::string(track->Album()) : "-";
    if (album.empty()) {
        album = _TSTR("tracklist_unknown_album");
    }
    /* the result already owns the duration for each album's first track. */
    if (const auto duration = this->parent.Tracks()->AlbumDurationSeconds(index)) {
        album += " - " + musik::duration::DurationWithHours(duration);
    }

    auto entry = std::make_shared<SingleLineEntry>(text::Ellipsize(album, this->GetWidth()));
    entry->SetAttrs(selected ? Color::ListItemHeaderHighlighted : Color::ListItemHeader);
    return entry;
}

Color TrackListView::Adapter::TrackColor(size_t index, int64_t id, bool selected) const {
    const bool playing = this->parent.playingIndex
        ? index == this->parent.playingIndex()
        : this->parent.playingId == id;
    if (playing) {
        return selected ? Color::ListItemHighlightedSelected : Color::ListItemSelected;
    }
    return selected ? Color::ListItemHighlighted : Color::Default;
}

IScrollAdapter::EntryPtr TrackListView::Adapter::TrackRow(size_t row, size_t index, bool selected, bool showSkeleton) {
    const auto id = this->parent.Tracks()->Id(index);
    const auto track = this->parent.resultWindow->CachedTrack(index);
    /* a row from a third library has display metadata but no usable track ID. */
    const bool loaded = track && (id == 0 || track->Value(MC_TRACK_FIELD_ID).data());
    std::string label;
    const bool unavailable = this->parent.activateQueueRow && track && !track->Title().data() &&
        !track->Artist().data() && !track->Album().data() && !track->Value(MC_TRACK_FIELD_DURATION).data();
    if (unavailable) {
        label = std::to_string(index + 1) + "   " + _TSTR("playqueue_unavailable");
    }
    else if (loaded || showSkeleton) {
        label = this->parent.renderer(loaded ? &*track : nullptr, id, row, this->GetWidth(), this->parent.trackNumType);
    }

    auto entry = std::make_shared<SingleLineEntry>(label);
    entry->SetAttrs((loaded || selected) ? this->TrackColor(index, id, selected) : Color::TextDisabled);
    return entry;
}
