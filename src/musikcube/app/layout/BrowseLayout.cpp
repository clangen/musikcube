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
#include "BrowseLayout.h"
#include <app/util/Locale.h>
#include <app/util/Messages.h>
#include <app/util/SettingKeys.h>
#include <app/util/WindowUtil.h>

using namespace musik::core;
using namespace musik::cube;
using namespace cursespp;

namespace keys = musik::cube::prefs::keys;

namespace {
    constexpr int kMaxCategoryWidth = 40;
    constexpr int kPlaylistTitleWidth = 22;
    constexpr int kFilterHeight = 3;
    constexpr int kFilterPadding = 0;
}

BrowseLayout::BrowseLayout(api::Context& context)
: LayoutBase()
, musikcore(context) {
    this->InitializeWindows();
}

BrowseLayout::~BrowseLayout() {
    this->categoryList->SetPlaylistSelectionGuard({});
    this->SaveSession();
}

void BrowseLayout::OnLayout() {
    const bool showFilter = this->showCategoryListFilter;
    const int cx = this->GetWidth();
    const int x = 0;
    int cy = this->GetHeight();
    int y = 0;

    const int categoryWidth = std::clamp(cx / 4, this->IsPlaylist() ? kPlaylistTitleWidth : 0, kMaxCategoryWidth);

    const int categoryListBottomMargin = showFilter ? kFilterHeight : 0;
    this->categoryList->MoveAndResize(x, y, categoryWidth, cy - categoryListBottomMargin);

    if (showFilter) {
        const bool refocusFilter = !this->categoryListFilter->IsVisible();
        this->categoryListFilter->Show();
        this->categoryListFilter->MoveAndResize(
            x + kFilterPadding, cy - kFilterHeight, categoryWidth - (2 * kFilterPadding), kFilterHeight);
        if (refocusFilter) {
            /* needs to be done during a subsequent tick in the event loop, as the
            widget isn't yet visible so can't receive focus. */
            this->Post(message::FocusBrowseFilter);
        }
    }
    else {
        this->categoryListFilter->SetText("");
        this->categoryListFilter->Hide();
    }

    if (this->IsPlaylist()) {
        this->playlistShortcuts->MoveAndResize(x + categoryWidth, y, cx - categoryWidth, 1);
        this->UpdatePlaylistHint();
        this->playlistShortcuts->Show();
        ++y;
        --cy;
    }
    else {
        this->playlistShortcuts->Hide();
    }

    this->trackList->MoveAndResize(x + categoryWidth, y, cx - categoryWidth, cy);

    this->categoryList->SetFocusOrder(0);
    this->categoryListFilter->SetFocusOrder(1);
    this->trackList->SetFocusOrder(2);
}

void BrowseLayout::InitializeWindows() {
    this->categoryList = std::make_shared<CategoryListView>(this->musikcore, MC_TRACK_FIELD_ARTIST);
    this->categoryList->SetPlaylistSelectionGuard([this](int64_t id) {
        return this->CanSelectPlaylist(id);
    });
    this->categoryList->MouseEvent.connect(this, &BrowseLayout::OnWindowMouseEvent);
    this->UpdateCategoryTitle();

    this->categoryListFilter = std::make_shared<TextInput>(TextInput::StyleBox);
    this->categoryListFilter->TextChanged.connect(this, &BrowseLayout::OnCategoryFilterChanged);
    this->categoryListFilter->EnterPressed.connect(this, &BrowseLayout::OnCategoryFilterEnterPressed);
    this->categoryListFilter->SetHint(_TSTR("search_filter_hint"));

    this->trackList = std::make_shared<TrackListView>(this->musikcore);
    this->trackList->FocusChanged.connect(this, &BrowseLayout::UpdatePlaylistHint);
    this->trackList->MouseEvent.connect(this, &BrowseLayout::OnWindowMouseEvent);

    this->playlistShortcuts = std::make_shared<ShortcutsWindow>();
    this->playlistShortcuts->SetChangedCallback([this](const std::string& key) {
        this->playlistShortcuts->SetActive("");
        if (this->GetFocus() == this->categoryListFilter) {
            this->SetFocus(this->categoryList);
        }
        for (auto command : { Hotkeys::BrowsePlaylistActions, Hotkeys::BrowsePlaylistsEditRules,
                 Hotkeys::BrowsePlaylistsFixedCopy, Hotkeys::BrowsePlaylistsSave, Hotkeys::PlayQueueMoveUp,
                 Hotkeys::PlayQueueMoveDown, Hotkeys::PlayQueueDelete })
        {
            if (key == Hotkeys::Label(command)) {
                this->KeyPress(Hotkeys::Get(command));
                return;
            }
        }
    });
    this->playlistShortcuts->Hide();

    this->AddWindow(this->categoryList);
    this->AddWindow(this->categoryListFilter);
    this->AddWindow(this->trackList);
    this->AddWindow(this->playlistShortcuts);

    this->categoryList->SelectionChanged.connect(this, &BrowseLayout::OnCategoryViewSelectionChanged);

    this->categoryList->Invalidated.connect(this, &BrowseLayout::OnListInvalidated);
    this->trackList->Invalidated.connect(this, &BrowseLayout::OnListInvalidated);
}

void BrowseLayout::LoadLastSession() {
    api::Settings session { MC_SETTINGS_SESSION };
    const std::string field = session.GetString(keys::LastBrowseCategoryType, "");
    const int64_t id = static_cast<int64_t>(session.GetDouble(keys::LastBrowseCategoryId, -1.0));
    if (field.size()) {
        this->SwitchCategory(field);
        this->categoryList->Requery(id);
    }
    this->showCategoryListFilter = session.GetBool(keys::LastBrowseFilterVisible, false);
    if (this->showCategoryListFilter) {
        const std::string filter = session.GetString(keys::LastBrowseFilter);
        if (filter != this->currentFilter) {
            this->categoryListFilter->SetText(filter);
        }
    }
}

void BrowseLayout::SaveSession() {
    api::Settings session { MC_SETTINGS_SESSION };
    const auto type = this->categoryList->GetFieldName();
    const double id = static_cast<double>(this->categoryList->GetSelectedId());
    session.SetString(keys::LastBrowseCategoryType, type);
    session.SetDouble(keys::LastBrowseCategoryId, id);
    session.SetBool(keys::LastBrowseFilterVisible, this->showCategoryListFilter);
    session.SetString(keys::LastBrowseFilter, this->currentFilter);
}

void BrowseLayout::OnIndexerProgress(int count) {
    this->Post(message::IndexerProgress);
}

void BrowseLayout::ProcessMessage(runtime::IMessage& event) {
    switch (event.Type()) {
        case message::IndexerProgress:
            if (!this->PlaylistModified()) {
                this->RefreshCategories();
            }
            break;

        case message::FocusBrowseFilter:
            this->SetFocus(this->categoryListFilter);
            break;

        case message::RequeryCategoryList:
            this->ApplyCategoryFilter();
            break;
    }

    LayoutBase::ProcessMessage(event);
}

void BrowseLayout::PlayFromTop() {
    this->trackList->PlayRow(0);
}

void BrowseLayout::SetOnHeaderClicked(HeaderClickHandler handler) {
    this->categoryListHeaderClickHandler = handler;
}

void BrowseLayout::OnWindowMouseEvent(Window* window, const IMouseHandler::Event* mouseEvent) {
    if (windowutil::WasHeaderClicked(window, mouseEvent)) {
        if (window == this->categoryList.get()) {
            if (this->categoryListHeaderClickHandler) {
                this->categoryListHeaderClickHandler();
            }
        }
        else if (window == this->trackList.get() && !this->IsPlaylist()) {
            this->ShowTrackSortOverlay();
        }
    }
}

bool BrowseLayout::KeyPress(const std::string& key) {
    if (this->pendingPlaylistActions) {
        this->pendingPlaylistActions.reset();
        this->UpdatePlaylistHint();
    }
    if (key == "KEY_ENTER") {
        if (this->GetFocus() != this->trackList) {
            return this->trackList->PlayRow(0);
        }
    }
    else if (Hotkeys::Is(Hotkeys::BrowseCategoryFilter, key)) {
        this->ToggleCategoryFilter();
        return true;
    }
    else if (!this->IsPlaylist() && Hotkeys::Is(Hotkeys::TrackListChangeSortOrder, key)) {
        this->ShowTrackSortOverlay();
        return true;
    }
    else if (Hotkeys::Is(Hotkeys::ViewRefresh, key)) {
        this->ConfirmLeave([this] {
            this->RefreshCategories();
        });
        return true;
    }
    else if (this->ProcessPlaylistOperation(key) || this->ProcessEditOperation(key)) {
        return true;
    }

    return LayoutBase::KeyPress(key);
}
