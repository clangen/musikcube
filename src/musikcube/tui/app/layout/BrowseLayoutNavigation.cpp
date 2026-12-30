#include <stdafx.h>
#include "BrowseLayout.h"
#include <app/overlay/TrackOverlays.h>
#include <app/util/Locale.h>
#include <app/util/Messages.h>
#include <app/util/SettingKeys.h>
#include <map>

using namespace musik::core;
using namespace musik::cube;
using namespace cursespp;

namespace keys = musik::cube::prefs::keys;

namespace {
    constexpr int kRequeryIntervalMs = 300;

    mc_track_search_order getDefaultTrackSort(const api::Settings& prefs) {
        const auto sort = static_cast<mc_track_search_order>(
            prefs.GetInt(keys::CategoryTrackListSortOrder, static_cast<int>(MC_TRACK_SEARCH_ALBUM)));
        return sort <= MC_TRACK_SEARCH_GENRE ? sort : MC_TRACK_SEARCH_ALBUM;
    }
}

void BrowseLayout::UpdateCategoryTitle() {
    static const std::map<std::string, std::string> titles {
        { MC_TRACK_FIELD_ARTIST, "browse_title_artists" },
        { MC_TRACK_FIELD_ALBUM, "browse_title_albums" },
        { MC_TRACK_FIELD_GENRE, "browse_title_genres" },
        { MC_TRACK_FIELD_ALBUM_ARTIST, "browse_title_album_artists" },
        { MC_LIBRARY_CATEGORY_PLAYLISTS, "browse_title_playlists" },
    };
    const auto field = this->categoryList->GetFieldName();
    const auto title = titles.find(field);
    this->categoryList->SetFrameTitle(_TSTR(title == titles.end() ? field : title->second));
}

void BrowseLayout::SwitchCategory(const std::string& fieldName) {
    if (this->PlaylistModified()) {
        this->ConfirmPendingPlaylistEdits([this, fieldName] {
            this->SwitchCategory(fieldName);
        });
        return;
    }
    this->categoryList->SetFieldName(fieldName);
    this->UpdateCategoryTitle();
    if (this->IsPlaylist()) {
        this->SetFocus(this->categoryList);
    }
    this->Layout();

    this->trackList->SetTrackNumType(fieldName == MC_LIBRARY_CATEGORY_PLAYLISTS
        ? TrackRowRenderers::TrackNumType::Sequential
        : TrackRowRenderers::TrackNumType::Metadata);
}

void BrowseLayout::ScrollTo(const std::string& fieldType, int64_t fieldId) {
    if (this->PlaylistModified()) {
        this->ConfirmPendingPlaylistEdits([this, fieldType, fieldId] {
            this->ScrollTo(fieldType, fieldId);
        });
        return;
    }
    this->SwitchCategory(fieldType);
    this->SetFocus(this->trackList);
    this->categoryList->RequeryWithField(fieldType, "", fieldId);
}

void BrowseLayout::RefreshCategories() {
    if (this->IsPlaylist()) {
        this->OnPlaylistChanged();
    }
    else {
        this->categoryList->Requery(this->categoryList->GetSelectedId());
    }
}

void BrowseLayout::ToggleCategoryFilter() {
    this->ConfirmPendingPlaylistEdits([this] {
        this->showCategoryListFilter = !this->showCategoryListFilter;
        this->Layout();
    });
}

void BrowseLayout::OnCategoryFilterChanged(TextInput*, std::string value) {
    if (this->PlaylistModified()) {
        if (value != this->currentFilter) {
            this->Debounce(message::RequeryCategoryList);
        }
        return;
    }
    this->currentFilter = value;
    this->Debounce(message::RequeryCategoryList, 0, 0, kRequeryIntervalMs);
}

void BrowseLayout::OnCategoryFilterEnterPressed(cursespp::TextInput*) {
    this->SetFocus(this->categoryList);
}

void BrowseLayout::ApplyCategoryFilter() {
    if (!this->IsPlaylist()) {
        this->categoryList->Requery(this->currentFilter, 0);
    }
    else if (!this->PlaylistModified()) {
        this->categoryList->FilterPlaylists(this->currentFilter);
    }
    else if (auto value = this->categoryListFilter->GetText(); value != this->currentFilter) {
        /* restore only after the text change signal has returned. */
        this->categoryListFilter->SetText(this->currentFilter);
        this->ConfirmPendingPlaylistEdits([this, value] {
            this->categoryListFilter->SetText(value);
        });
    }
}

void BrowseLayout::OnCategoryViewSelectionChanged(ListWindow*, size_t, size_t) {
    if (!this->PlaylistModified()) {
        this->RequeryTrackList();
    }
}

void BrowseLayout::OnListInvalidated(ListWindow* view, size_t) {
    /* a sync can invalidate the category list while a manual playlist has unsaved edits. */
    if (view == this->categoryList.get() && !this->PlaylistModified()) {
        this->RequeryTrackList(!this->IsPlaylist());
    }
    if (this->pendingPlaylistActions && !this->categoryList->Loading() && !this->trackList->Loading()) {
        const auto id = *this->pendingPlaylistActions;
        this->pendingPlaylistActions.reset();
        if (this->IsPlaylist() && this->categoryList->GetSelectedId() == id &&
            (this->categoryList->IsFocused() || this->trackList->IsFocused()))
        {
            this->ShowPlaylistActions();
        }
    }
    this->UpdatePlaylistHint();
}

void BrowseLayout::RequeryTrackList(bool refresh) {
    const auto show = [this, refresh](TrackSource source) {
        if (refresh) {
            this->trackList->Refresh(std::move(source));
        }
        else {
            this->trackList->Show(std::move(source));
        }
    };

    if (this->IsPlaylist()) {
        this->UpdatePlaylistHint();
        if (const auto* playlist = this->categoryList->SelectedPlaylist()) {
            show(PlaylistTracks {
                .id = playlist->id,
                .kind = playlist->kind,
            });
        }
        else {
            this->trackList->Reset();
            this->trackList->SetFrameTitle(_TSTR("playlist_order"));
        }
    }
    else if (const auto id = this->categoryList->GetSelectedId(); id != -1) {
        const auto order = getDefaultTrackSort(this->prefs);
        show(CategoryTracks {
            .field = this->categoryList->GetFieldName(),
            .id = id,
            .order = order,
        });
        const auto sortName = TrackOverlays::TrackSortName(order);
        this->trackList->SetFrameTitle(u8fmt(_TSTR("browse_title_tracks"), sortName.c_str()));
    }
    else {
        this->trackList->Reset();
    }

    this->SetManualEdit(ManualEdit::Clean);
}

void BrowseLayout::ShowTrackSortOverlay() {
    TrackOverlays::ShowTrackSearchSortOverlay(getDefaultTrackSort(this->prefs), [this](mc_track_search_order type) {
        this->prefs.SetInt(keys::CategoryTrackListSortOrder, static_cast<int>(type));
        this->RequeryTrackList();
    });
}
