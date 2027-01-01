#include "app/main-window.h"
#include "shared/layout/display-scale.h"

void MainWindow::InsetCell(RECT& cell, const wtl::DisplayScale& scale) {
    cell.left += scale.Pixels(FrameLayout::ListTextInset);
    cell.right -= scale.Pixels(FrameLayout::ListTextEndInset);
}

void MainWindow::CreateLibraryControls() {
    reconnect.Create(m_hWnd, CWindow::rcDefault, Localize(L"reconnect").c_str(), WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
        0, IDC_RECONNECT);
    this->editConnection.Create(m_hWnd, CWindow::rcDefault, Localize(L"edit_connection").c_str(),
        WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, IDC_EDIT_CONNECTION);
    navigation.search.Create(m_hWnd, CWindow::rcDefault, L"", WS_CHILD | ES_MULTILINE | ES_AUTOHSCROLL, 0, Search);
    navigation.search.SetParent(navigation.sidebar);
    SetWindowSubclass(navigation.search, SearchInput, 1, reinterpret_cast<DWORD_PTR>(this));
    sourcePane.SetControls(navigation.sidebar);
    PositionSearch();
    categories.artistHeading.Create(m_hWnd, CWindow::rcDefault, L"Artists",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX | SS_NOTIFY);
    categories.albumHeading.Create(m_hWnd, CWindow::rcDefault, L"Albums",
        WS_CHILD | WS_VISIBLE | SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX | SS_NOTIFY);
    categories.artists.Create(m_hWnd, CWindow::rcDefault, nullptr,
        WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_OWNERDATA | LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS, 0,
        Artists);
    categories.albums.Create(m_hWnd, CWindow::rcDefault, nullptr,
        WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_OWNERDATA | LVS_NOCOLUMNHEADER | LVS_SHOWSELALWAYS, 0,
        Albums);
    categories.genreHeading.Create(
        m_hWnd, CWindow::rcDefault, L"Genres", WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_NOPREFIX | SS_NOTIFY);
    for (HWND heading :
        { categories.genreHeading.m_hWnd, categories.artistHeading.m_hWnd, categories.albumHeading.m_hWnd })
    {
        AttachDockHeading(heading);
    }

    categories.genres.Create(m_hWnd, CWindow::rcDefault, nullptr, categories.artists.GetStyle(), 0, Genres);
    categories.genres.InsertColumn(0, L"Genre", LVCFMT_LEFT, 0);
    categories.artists.InsertColumn(0, L"Artist", LVCFMT_LEFT, 0);
    categories.albums.InsertColumn(0, L"Album", LVCFMT_LEFT, 0);
    CListViewCtrl lists[] { categories.genres, categories.artists, categories.albums };
    for (size_t i = 0; i < std::size(lists); ++i) {
        lists[i].SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP);
        categories.lists[i].Attach(lists[i]);
        categories.lists[i].FillColumn(0);
        SetWindowSubclass(lists[i], CategoryTyping, 1, reinterpret_cast<DWORD_PTR>(this));
    }

    equalizerHeading.Create(
        m_hWnd, CWindow::rcDefault, L"Equalizer", WS_CHILD | SS_CENTERIMAGE | SS_NOPREFIX | SS_NOTIFY);
    AttachDockHeading(equalizerHeading);
    trackList.control.Create(m_hWnd, CWindow::rcDefault, nullptr,
        WS_CHILD | WS_VISIBLE | WS_BORDER | LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS, 0, Tracks);
    trackList.control.SetExtendedListViewStyle(LVS_EX_FULLROWSELECT | LVS_EX_LABELTIP | LVS_EX_HEADERDRAGDROP);
    trackList.InsertColumns();
    int columnOrder[] = { 0, 1, 3, 2, 4, 6, 5 };
    trackList.control.SetColumnOrderArray(7, columnOrder);
    trackList.libraryLabel = [this](size_t row) -> std::wstring {
        if (!trackList.window || row >= trackList.window->Result().Size()) {
            return {};
        }
        try {
            if (!trackList.window->Result().Id(row)) {
                // Restored local entries have no library handle until the server connects.
                return session.playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL
                    ? Localize(L"track_library_offline")
                    : std::wstring {};
            }
            const auto trackLibrary = trackList.window->Result().Ref(row).GetLibrary();
            if (connections) {
                auto label = connections->LibraryTitle(trackLibrary);
                if (!label.empty()) {
                    return label;
                }
            }
            const auto status = trackLibrary.GetStatus();
            if (status.kind == MC_LIBRARY_LOCAL) {
                return Localize(L"local");
            }
            return Localize(status.state == MC_LIBRARY_CONNECTED ? L"remote" : L"track_library_offline");
        }
        catch (const api::Error&) {
            return Localize(L"track_library_offline");
        }
    };
}

bool MainWindow::IsActiveTrack(int row) const {
    if (!transport.hasActiveTrack || !trackList.window || row < 0 || size_t(row) >= trackList.window->Result().Size()) {
        return false;
    }

    if (navigation.showQueue && visibleQueue) {
        return trackList.SourceRow(row) == visibleQueue->CurrentIndex();
    }

    return transport.playingId && trackList.window->Result().Id(trackList.SourceRow(row)) == transport.playingId;
}

bool MainWindow::IsUnavailable(int row, const std::optional<api::Track>& track) const {
    if (!navigation.showQueue || !trackList.window) {
        return false;
    }

    // A completed read with no fields means this queue entry couldn't be resolved.
    if (track && !track->Title().data() && !track->Artist().data() && !track->Album().data() && !track->Duration() &&
        !track->Value(MC_TRACK_FIELD_SOURCE_ID).data())
    {
        return true;
    }

    // Reconnecting replaces the page cache. Keep the offline tint while the
    // replacement page loads, even when the old metadata is still cached.
    const auto& tracks = trackList.window->Result();
    const auto index = trackList.SourceRow(row);
    try {
        if (!tracks.Id(index)) {
            // Server-controlled queues can include display-only tracks.
            return !track && session.playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL;
        }
        return tracks.Ref(index).GetLibrary().GetStatus().state != MC_LIBRARY_CONNECTED;
    }
    catch (const api::Error&) {
        return true;
    }
}

void MainWindow::RequestCategoryPages() {
    if (!categoryPagesQueued) {
        categoryPagesQueued = PostMessage(LoadCategoryPages) != FALSE;
    }
}

LRESULT MainWindow::OnLoadCategoryPages(UINT, WPARAM, LPARAM, BOOL&) {
    categoryPagesQueued = false;
    categories.LoadVisible();
    return 0;
}

void MainWindow::RequestVisible() {
    if (!visibleQueued) {
        visibleQueued = PostMessage(LoadVisible) != FALSE;
    }
}

LRESULT MainWindow::OnLoadVisible(UINT, WPARAM, LPARAM, BOOL&) {
    visibleQueued = false;
    auto result = trackList.LoadVisible();

    if (result != MC_OK && result != MC_ERROR_BUSY && result != MC_ERROR_QUEUE_FULL) {
        Report(result);
    }

    return 0;
}

int MainWindow::RatingSlotPixels(int available) const {
    return std::clamp(available / 5, 0, this->Scale(RatingSlotWidth));
}

LRESULT MainWindow::OnTrackClick(int, LPNMHDR header, BOOL&) {
    const auto& click = *reinterpret_cast<NMITEMACTIVATE*>(header);

    if (click.iItem < 0 || click.iSubItem != TrackSortRows::RatingColumn || !trackList.window) {
        return 0;
    }

    const auto row = trackList.DisplayRow(click.iItem);

    if (!row || IsUnavailable(click.iItem, row)) {
        return 0;
    }

    auto columnHeader = trackList.control.GetHeader();
    RECT cell {};

    if (!columnHeader.GetItemRect(TrackSortRows::RatingColumn, &cell)) {
        return 0;
    }

    ::MapWindowPoints(columnHeader, trackList.control, reinterpret_cast<POINT*>(&cell), 2);
    InsetCell(cell, wtl::DisplayScale::For(trackList.control, frameLayout.zoomPercent));
    const int width = this->RatingSlotPixels(cell.right - cell.left);
    const int offset = click.ptAction.x - cell.left;

    if (offset < 0 || offset >= width * 5) {
        return 0;
    }

    const uint32_t slot = offset / width + 1;
    const uint32_t rating = row->Rating().value_or(0) == slot ? 0 : slot;

    try {
        auto track = trackList.window->Result().Ref(trackList.SourceRow(click.iItem));
        track.SetRating(*session.musikcore, rating, [this](mc_result result, std::string_view) {
            if (this->closing) {
                return;
            }

            if (result != MC_OK) {
                this->Report(result);
            }
            else if (navigation.showQueue) {
                this->RefreshQueue(QueueRefresh::Metadata);
            }
            else if (navigation.selectedPlaylist) {
                this->OpenSelectedPlaylist();
            }
            else {
                this->Refresh();
            }
        });
    }
    catch (const api::Error& error) {
        this->Report(error.Result());
    }

    return 0;
}

LRESULT MainWindow::OnActivate(int, LPNMHDR header, BOOL&) {
    if (reinterpret_cast<NMITEMACTIVATE*>(header)->iSubItem == TrackSortRows::RatingColumn) {
        return 0;
    }

    PlaySelection();
    return 0;
}

LRESULT MainWindow::OnKeyDown(int, LPNMHDR header, BOOL&) {
    const auto key = reinterpret_cast<NMLVKEYDOWN*>(header)->wVKey;

    if (header->idFrom == Tracks && key == VK_DELETE && (navigation.showQueue || navigation.CanEditPlaylistRows())) {
        try {
            RemoveSelectedRows(trackList.control.GetNextItem(-1, LVNI_SELECTED));
        }
        catch (const api::Error& error) {
            Report(error.Result());
        }
    }

    if (header->idFrom == Tracks && key == VK_RETURN) {
        PlaySelection();
    }

    return 0;
}

LRESULT MainWindow::OnColumnClick(int, LPNMHDR header, BOOL&) {
    int column = reinterpret_cast<NMLISTVIEW*>(header)->iSubItem;

    if ((navigation.showQueue || navigation.selectedPlaylist) && trackList.manualColumn == column &&
        trackList.manualDescending)
    {
        trackList.manualColumn = -1;
        trackList.manualDescending = false;
    }
    else if (!trackList.SelectSort(column, navigation.showQueue || navigation.selectedPlaylist)) {
        return 0;
    }

    if (navigation.showQueue) {
        visibleQueue.reset();
        RefreshQueue();
    }
    else if (navigation.selectedPlaylist) {
        OpenSelectedPlaylist();
    }
    else {
        Refresh();
    }

    return 0;
}

CategoryField MainWindow::CategoryFor(UINT_PTR controlId) {
    return controlId == Genres ? CategoryField::Genre
        : controlId == Artists ? CategoryField::Artist
                               : CategoryField::Album;
}

bool MainWindow::SelectAll(HWND target) {
    if (target == trackList.control) {
        trackList.control.SetItemState(-1, LVIS_SELECTED, LVIS_SELECTED);

        return true;
    }

    if (target != categories.artists && target != categories.genres && target != categories.albums) {
        return false;
    }

    categories.updatingCategories = true;
    CListViewCtrl(target).SetItemState(-1, LVIS_SELECTED, LVIS_SELECTED);
    categories.updatingCategories = false;
    QueueCategorySelection(CategoryFor(::GetDlgCtrlID(target)), -1);

    return true;
}
