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
#include <app/overlay/PlayQueueOverlays.h>
#include <app/util/Hotkeys.h>
#include <cursespp/Colors.h>
#include <cursespp/SingleLineEntry.h>
#include <cursespp/Text.h>
#include <musikcore/common/String.h>
#include <musikcore/log.hpp>
#include <algorithm>
#include <charconv>
#include <iterator>
#include <map>

using namespace musik::core;
using namespace musik::cube;
using namespace cursespp;

namespace {
    std::string getFieldIdColumn(const std::string& field) {
        static const std::map<std::string, std::string> columns {
            { MC_TRACK_FIELD_ALBUM, MC_TRACK_FIELD_ALBUM_ID },
            { MC_TRACK_FIELD_ARTIST, MC_TRACK_FIELD_VISUAL_ARTIST_ID },
            { MC_TRACK_FIELD_ALBUM_ARTIST, MC_TRACK_FIELD_ALBUM_ARTIST_ID },
            { MC_TRACK_FIELD_GENRE, MC_TRACK_FIELD_VISUAL_GENRE_ID },
        };
        const auto it = columns.find(field);
        return it == columns.end() ? "" : it->second;
    }
}

CategoryListView::CategoryListView(api::Context& musikcore, const std::string& fieldName)
: ListWindow(nullptr)
, musikcore(musikcore)
, playback(musikcore.GetPlayback())
, adapter(*this)
, fieldName(fieldName)
, fieldIdColumn(getFieldIdColumn(fieldName))
{
    this->queueListener = this->playback.RegisterQueueListener([this](const mc_play_queue_event&) {
        this->RefreshPlayingCategory();
    });
    this->RefreshPlayingCategory();
}

CategoryListView::~CategoryListView() {
    this->queueListener.UnregisterListener();
    this->CancelQuery();
    this->ClearPlayingCategory();
}

void CategoryListView::OnVisibilityChanged(bool visible) {
    ListWindow::OnVisibilityChanged(visible);

    this->RefreshPlayingCategory();
    if (visible && !this->activeQuery && !this->ShowingPlaylists()) {
        this->Requery(this->GetSelectedId());
    }
}

void CategoryListView::OnParentVisibilityChanged(bool visible) {
    ListWindow::OnParentVisibilityChanged(visible);
    this->RefreshPlayingCategory();
}

void CategoryListView::SetFieldName(const std::string& fieldName) {
    if (fieldName != this->fieldName) {
        this->RequeryWithField(fieldName, this->filter);
    }
}

void CategoryListView::RequeryWithField(
    const std::string& fieldName,
    const std::string& filter,
    int64_t selectAfterQuery)
{
    this->RequeryWithField(this->matchType, fieldName, filter, selectAfterQuery);
}

void CategoryListView::Requery(mc_track_search_mode matchType, const std::string& filter, int64_t selectAfterQuery) {
    this->RequeryWithField(matchType, this->fieldName, filter, selectAfterQuery);
}

void CategoryListView::Requery(const std::string& filter, int64_t selectAfterQuery) {
    this->RequeryWithField(this->matchType, this->fieldName, filter, selectAfterQuery);
}

void CategoryListView::Requery(int64_t selectAfterQuery) {
    this->RequeryWithField(this->matchType, this->fieldName, this->filter, selectAfterQuery);
}

void CategoryListView::CancelQuery() {
    this->categoryWork.Invalidate();
    if (this->activeQuery) {
        this->musikcore.Cancel(std::exchange(this->activeQuery, 0));
    }
}

void CategoryListView::Reset() {
    this->CancelQuery();
    this->ClearPlayingCategory();
    this->selectAfterQuery = -1;
    this->metadata.clear();
    this->playlists.clear();
    this->visiblePlaylists.clear();
    this->listingFailed = false;
    this->OnAdapterChanged();
}

void CategoryListView::RequeryWithField(mc_track_search_mode matchType, const std::string& fieldName,
    const std::string& filter, int64_t selectAfterQuery)
{
    /* a refresh keeps the existing rows visible. switching fields invalidates
    the rows and any pending lookup of the playing track's category. */
    if (fieldName == this->fieldName) {
        this->CancelQuery();
    }
    else {
        this->fieldName = fieldName;
        this->fieldIdColumn = getFieldIdColumn(fieldName);
        this->Reset();
    }

    this->matchType = matchType;
    this->selectAfterQuery = selectAfterQuery;
    this->filter = filter;
    if (this->ShowingPlaylists()) {
        this->ReadPlaylists();
        return;
    }

    try {
        this->ReadCategoryPage(std::make_shared<std::vector<api::CategoryEntry>>());
    }
    catch (const api::Error& error) {
        if (error.Result() == MC_ERROR_NOT_FOUND) {
            this->ApplyCategories({});
        }
    }
}

void CategoryListView::ReadCategoryPage(std::shared_ptr<std::vector<api::CategoryEntry>> categories) {
    const api::CategoryNameQuery query {
        .field = this->fieldName,
        .nameFilter = this->filter,
        .nameMatchMode = this->matchType,
        .offset = categories->size(),
        .limit = MC_CATEGORY_QUERY_MAX_LIMIT,
    };
    this->activeQuery = this->musikcore.FilterCategoriesByName(query,
        this->categoryWork.Wrap([this, categories](mc_result status, api::CategoryPage result, std::string_view) {
            auto& page = result.entries;
            this->activeQuery = 0;
            if (status != MC_OK) {
                return;
            }
            const bool complete = page.empty() || categories->size() + page.size() >= result.total;
            categories->insert(
                categories->end(), std::make_move_iterator(page.begin()), std::make_move_iterator(page.end()));
            if (complete) {
                this->ApplyCategories(std::move(*categories));
                this->RefreshPlayingCategory();
            }
            else {
                try {
                    this->ReadCategoryPage(categories);
                }
                catch (const api::Error&) {
                    this->activeQuery = 0;
                }
            }
        }));
}

void CategoryListView::ApplyCategories(std::vector<api::CategoryEntry> categories) {
    this->metadata = std::move(categories);
    if (this->selectAfterQuery != -1LL) {
        const auto selected = std::find_if(this->metadata.begin(), this->metadata.end(), [this](const auto& entry) {
            return entry.key == this->selectAfterQuery;
        });
        const auto index = selected == this->metadata.end() ? 0 : std::distance(this->metadata.begin(), selected);
        this->SetSelectedIndex(index);
        if (!this->IsEntryVisible(index)) {
            this->ScrollTo(index == 0 ? 0 : index - 1);
        }
    }
    this->OnAdapterChanged();
    this->OnInvalidated();
}

int64_t CategoryListView::GetSelectedId() {
    if (this->ShowingPlaylists()) {
        const auto* entry = this->SelectedPlaylist();
        return entry ? entry->id : -1;
    }
    size_t index = this->GetSelectedIndex();
    if (index != NO_SELECTION && index < this->metadata.size()) {
        return this->metadata[index].key;
    }
    return this->metadata.empty() ? this->selectAfterQuery : -1LL;
}

std::string CategoryListView::GetSelectedValue() {
    if (const auto* entry = this->SelectedPlaylist()) {
        return entry->name;
    }
    size_t index = this->GetSelectedIndex();
    if (index != NO_SELECTION && index < this->metadata.size()) {
        return this->metadata[index].value;
    }
    return "";
}

void CategoryListView::ClearPlayingCategory() {
    this->playingWork.Invalidate();
    if (this->playingQuery) {
        this->musikcore.Cancel(std::exchange(this->playingQuery, 0));
    }
    this->playingCategoryId.reset();
    this->playingCategoryName.clear();
}

void CategoryListView::RefreshPlayingCategory() {
    this->ClearPlayingCategory();
    this->OnAdapterChanged();

    if (this->ShowingPlaylists()) {
        return;
    }

    /* category IDs are local to the library being browsed. */
    try {
        const auto track = this->playback.CurrentTrack();
        const auto library = this->musikcore.GetLibrary();
        if (!track || !library || !track->GetLibrary().SameLibrary(*library) || !this->IsVisible() ||
            !this->IsParentVisible())
        {
            return;
        }

        const auto& field = this->fieldIdColumn.empty() ? this->fieldName : this->fieldIdColumn;
        this->playingQuery = track->Read(this->musikcore, { field },
            this->playingWork.Wrap([this](mc_result status, api::TrackPage page, std::string_view) {
                this->playingQuery = 0;
                if (status != MC_OK || !page.Size()) {
                    return;
                }

                const auto track = page.Track(0);
                if (this->fieldIdColumn.empty()) {
                    this->playingCategoryName = track.Value(this->fieldName);
                }
                else {
                    const auto value = track.Value(this->fieldIdColumn);
                    if (!value.empty()) {
                        int64_t id = 0;
                        const auto end = value.data() + value.size();
                        const auto parsed = std::from_chars(value.data(), end, id);
                        if (parsed.ec == std::errc {} && parsed.ptr == end) {
                            this->playingCategoryId = id;
                        }
                    }
                }
                this->OnAdapterChanged();
            }));
    }
    catch (const api::Error& error) {
        musik::core::api::WriteLog(MC_LOG_ERROR, "CategoryListView", error.what());
    }
}

bool CategoryListView::IsPlayingCategory(const api::CategoryEntry& entry) const {
    return this->fieldIdColumn.empty()
        ? !this->playingCategoryName.empty() && entry.value == this->playingCategoryName
        : this->playingCategoryId == entry.key;
}

void CategoryListView::ScrollToPlaying() {
    const auto playing = std::find_if(this->metadata.begin(), this->metadata.end(), [this](const auto& entry) {
        return this->IsPlayingCategory(entry);
    });
    if (playing != this->metadata.end()) {
        const auto selected = static_cast<size_t>(playing - this->metadata.begin());
        this->SetSelectedIndex(selected);
        this->ScrollTo(selected);
    }
}

bool CategoryListView::KeyPress(const std::string& key) {
    if (Hotkeys::Is(Hotkeys::ContextMenu, key)) {
        this->ShowContextMenu();
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::NavigateJumpToPlaying, key)) {
        this->ScrollToPlaying();
        return true;
    }

    return ListWindow::KeyPress(key);
}

bool CategoryListView::OnEntryContextMenu(size_t index) {
    ListWindow::OnEntryContextMenu(index);
    this->ShowContextMenu();
    return true;
}

void CategoryListView::ShowContextMenu() {
    int64_t id = this->GetSelectedId();

    if (id != -1LL) {
        PlayQueueOverlays::ShowAddCategoryOverlay(this->musikcore, this->categoryWork.CurrentToken(), this->fieldName,
            this->GetSelectedValue(), id, this->addToPlaylist);
    }
}

IScrollAdapter& CategoryListView::GetScrollAdapter() {
    return this->adapter;
}

size_t CategoryListView::Adapter::GetEntryCount() {
    return this->parent.ShowingPlaylists() ? this->parent.visiblePlaylists.size() : this->parent.metadata.size();
}

IScrollAdapter::EntryPtr CategoryListView::Adapter::GetEntry(cursespp::ScrollableWindow*, size_t index) {
    const bool playlist = this->parent.ShowingPlaylists();
    std::string value = playlist
        ? PlaylistRowLabel(this->parent.playlists, this->parent.visiblePlaylists[index])
        : this->parent.metadata[index].value;
    if (sdk::str::Trim(value).empty()) {
        value = "(unknown)";
    }

    const bool selected = index == this->parent.GetSelectedIndex();
    auto entry = std::make_shared<SingleLineEntry>(text::Ellipsize(value, this->GetWidth()));
    if (!playlist && this->parent.IsPlayingCategory(this->parent.metadata[index])) {
        entry->SetAttrs(selected ? Color::ListItemHighlightedSelected : Color::ListItemSelected);
    }
    else {
        entry->SetAttrs(selected ? Color::ListItemHighlighted : Color::Default);
    }
    return entry;
}
