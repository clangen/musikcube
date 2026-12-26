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
#include "CategoryListView.h"
#include <app/model/Playlists.h>
#include <musikcore/common/String.h>
#include <musikcore/log.hpp>

using namespace cursespp;
using namespace musik::core;
using namespace musik::cube;

void CategoryListView::ReadPlaylists() {
    this->listingFailed = false;
    try {
        this->activeQuery = this->musikcore.ListPlaylists(this->categoryWork.Wrap(
            [this](mc_result status, std::vector<api::PlaylistEntry> entries, std::string_view) {
                this->activeQuery = 0;
                this->listingFailed = status != MC_OK;
                GroupPlaylists(entries);
                this->playlists = std::move(entries);
                this->UpdateVisiblePlaylists();
            }));
    }
    catch (const api::Error& error) {
        this->listingFailed = true;
        this->playlists.clear();
        this->UpdateVisiblePlaylists();
        api::WriteLog(MC_LOG_ERROR, "CategoryListView", error.what());
    }
}

void CategoryListView::RefreshPlaylists() {
    /* keep a pending jump to a newly saved ID across its change notification. */
    this->Requery(this->activeQuery ? this->selectAfterQuery : this->GetSelectedId());
}

bool CategoryListView::SetSelectedIndex(size_t index) {
    /* veto before mutation. restoring the index from `SelectionChanged` would re-enter its signal lock. */
    if (this->selectionGuard && index != this->GetSelectedIndex()) {
        if (const auto* entry = this->PlaylistAt(index); entry && !this->selectionGuard(entry->id)) {
            return false;
        }
    }
    return ListWindow::SetSelectedIndex(index);
}

void CategoryListView::OnSelectionChanged(size_t newIndex, size_t oldIndex) {
    ListWindow::OnSelectionChanged(newIndex, oldIndex);
    /* a selection made during a refresh takes precedence over the initial target. */
    if (this->activeQuery && this->ShowingPlaylists()) {
        this->selectAfterQuery = this->GetSelectedId();
    }
}

void CategoryListView::FilterPlaylists(const std::string& value) {
    this->selectAfterQuery = this->GetSelectedId();
    this->filter = value;
    this->UpdateVisiblePlaylists();
}

void CategoryListView::UpdateVisiblePlaylists() {
    /* filter the cached list by index. clearing the filter restores the original
    order, and duplicate names keep the same labels across searches. */
    const auto term = sdk::str::ToLowerCopy(this->filter);
    this->visiblePlaylists.clear();
    size_t selected = 0;
    for (size_t i = 0; i < this->playlists.size(); ++i) {
        const auto& entry = this->playlists[i];
        if (!term.empty() && sdk::str::ToLowerCopy(entry.name).find(term) == std::string::npos) {
            continue;
        }
        if (entry.id == this->selectAfterQuery) {
            selected = this->visiblePlaylists.size();
        }
        this->visiblePlaylists.push_back(i);
    }
    this->SetSelectedIndex(this->visiblePlaylists.empty() ? NO_SELECTION : selected);
    this->OnAdapterChanged();
    if (!this->visiblePlaylists.empty() && !this->IsEntryVisible(selected)) {
        this->ScrollTo(selected);
    }
    this->OnInvalidated();
}

const api::PlaylistEntry* CategoryListView::PlaylistAt(size_t index) const {
    return index < this->visiblePlaylists.size() ? &this->playlists[this->visiblePlaylists[index]] : nullptr;
}

const api::PlaylistEntry* CategoryListView::SelectedPlaylist() {
    return this->PlaylistAt(this->GetSelectedIndex());
}
