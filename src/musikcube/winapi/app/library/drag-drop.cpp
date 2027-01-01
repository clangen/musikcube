#include "app/main-window.h"

MainWindow::DropTarget MainWindow::FindDropTarget(POINT point) {
    DropTarget target;

    if (dragRow < 0 || dragVersion != trackList.generation ||
        (!categoryTrackDrag && !draggedPlaylist && !trackList.window))
    {
        return target;
    }

    ClientToScreen(&point);
    auto child = WindowFromPoint(point);

    if (child == navigation.sidebar) {
        navigation.sidebar.ScreenToClient(&point);
        int row = SidebarRowAt(point);
        int index = navigation.PlaylistIndex(row);

        if (row == Navigation::NowPlayingRow && (draggedPlaylist || !navigation.showQueue) && CanQueueSelection()) {
            target.sidebarRow = row;
        }
        else if (!draggedPlaylist && navigation.writable && !writePending && index >= 0 &&
            size_t(index) < navigation.playlists.size() &&
            (categoryTrackDrag ? CategoryDropCompatible(navigation.playlists[index])
                               : dragSelection.Accepts(navigation.playlists[index])))
        {
            target.sidebarRow = row;
        }
    }
    else if (child == trackList.control && !categoryTrackDrag && !draggedPlaylist && trackList.manualColumn < 0 &&
        ((!writePending && navigation.CanEditPlaylistRows()) ||
            (navigation.showQueue && !queueRemoval.Pending() && dragSelection.rows.size() == 1)))
    {
        trackList.control.ScreenToClient(&point);
        LVHITTESTINFO hit {};
        hit.pt = point;
        int row = trackList.control.HitTest(&hit);
        RECT bounds {};

        if (row >= 0 && trackList.control.GetItemRect(row, &bounds, LVIR_BOUNDS)) {
            target.trackRow = row;
            target.after = point.y >= (bounds.top + bounds.bottom) / 2;
        }
    }

    return target;
}

void MainWindow::ShowDropTarget(DropTarget target) {
    ChangeSidebarHighlight(navigation.dropPlaylistRow, target.sidebarRow);

    if (target.trackRow != dropTrackRow || target.after != dropAfter) {
        int previous = dropTrackRow;
        dropTrackRow = target.trackRow;
        dropAfter = target.after;

        if (previous >= 0) {
            trackList.control.RedrawItems(previous, previous);
        }

        if (dropTrackRow >= 0) {
            trackList.control.RedrawItems(dropTrackRow, dropTrackRow);
        }
    }
}

PlaylistSelection MainWindow::CollectSelection(int anchor) const {
    const auto scope = navigation.SelectedSource();

    auto selection = PlaylistSelection::Collect(
        trackList, anchor, navigation.selectedPlaylist || navigation.showQueue ? std::nullopt : scope);
    if (navigation.showQueue) {
        for (auto row : selection.rows) {
            const auto& tracks = trackList.window->Result();
            if (!library || !tracks.Id(row) || !tracks.Ref(row).GetLibrary().SameLibrary(*library)) {
                selection.compatible = false;
                break;
            }
        }
    }
    return selection;
}

bool MainWindow::CanQueueSelection() const {
    if (!session.playback || !library || queueRemoval.Pending()) {
        return false;
    }
    try {
        return this->session.playback->Status().availability == MC_PLAYBACK_READY;
    }
    catch (const api::Error&) {
        return false;
    }
}

void MainWindow::QueueSelection(const PlaylistSelection& selection, mc_playback_track_action action) {
    if (!trackList.window || selection.rows.empty() || !CanQueueSelection()) {
        return;
    }
    auto tracks = trackList.window->Result().CopyRows(selection.rows.data(), selection.rows.size());
    Report(session.playback->InsertResult(tracks, action));
}

void MainWindow::QueuePlaylist(int64_t playlist) {
    const auto ticket = collectionTicket;
    library->OpenPlaylist(
        *session.musikcore, playlist, [this, ticket](mc_result result, api::TrackList tracks, std::string_view) {
            if (closing || collectionTicket != ticket) {
                return;
            }
            if (result != MC_OK) {
                Report(result);
            }
            else if (tracks.Size() && CanQueueSelection()) {
                Report(session.playback->InsertResult(tracks, MC_PLAYBACK_TRACK_APPEND));
            }
        });
}

bool MainWindow::CategoryDropCompatible(const api::PlaylistEntry& target) const {
    auto source = navigation.SelectedSource();

    return navigation.writable && target.kind == MC_PLAYLIST_MANUAL &&
        (!target.sourceId || (source && *target.sourceId == *source));
}

bool MainWindow::PrepareCategoryAction(LPNMHDR header, int row) {
    if (!library || !session.musikcore || navigation.showQueue || navigation.selectedPlaylist || row < 0 ||
        writePending)
    {
        return false;
    }

    auto field = CategoryFor(header->idFrom);

    if (row > 0 && !categories.Select(field, row)) {
        return false;
    }

    categorySelectionChanges = {};
    trackList.ResetLibrarySort();
    this->RefreshFilters(true);

    return true;
}

void MainWindow::QueryCategoryTracks(std::function<void(api::TrackList)> complete) {
    int length = navigation.search.GetWindowTextLength();
    std::wstring value(length + 1, L'\0');
    navigation.search.GetWindowText(value.data(), length + 1);
    value.resize(length);
    auto text = wtl::Utf8(value);
    api::TrackSearch query;
    query.filter.trackFilter = text;
    query.filter.selections = categories.EffectiveSelections(categories.constraints);
    query.order = trackList.order;
    auto version = trackList.generation;
    library->OpenTrackSearch(*session.musikcore, query,
        [this, version, complete = std::move(complete)](mc_result result, api::TrackList tracks, std::string_view) {
            if (closing || version != trackList.generation) {
                return;
            }

            if (result != MC_OK) {
                Report(result);
                return;
            }

            complete(std::move(tracks));
        });
}

void MainWindow::AppendCategoryTracks(const api::PlaylistEntry& playlist) {
    if (!CategoryDropCompatible(playlist)) {
        return;
    }

    QueryCategoryTracks([this, id = playlist.id, ticket = this->collectionTicket](api::TrackList tracks) {
        if (writePending || tracks.Size() == 0) {
            return;
        }

        std::vector<int64_t> ids;
        ids.reserve(tracks.Size());

        for (size_t row = 0; row < tracks.Size(); ++row) {
            ids.push_back(tracks.Id(row));
        }

        try {
            library->AppendPlaylistByIds(
                *session.musikcore, id, ids, [this, id, ticket](mc_result result, int64_t, std::string_view) {
                    this->PlaylistRowsWritten(result, ticket, id);
                });
            writePending = true;
        }
        catch (const api::Error& error) {
            Report(error.Result());
        }
    });
}

LRESULT MainWindow::OnCategoryDrag(int, LPNMHDR header, BOOL&) {
    int row = reinterpret_cast<NMLISTVIEW*>(header)->iItem;

    try {
        if (PrepareCategoryAction(header, row)) {
            categoryTrackDrag = true;
            dragRow = row;
            dragVersion = trackList.generation;
            SetCapture();
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }

    return 0;
}

LRESULT MainWindow::OnCategoryActivate(int, LPNMHDR header, BOOL&) {
    int row = reinterpret_cast<NMITEMACTIVATE*>(header)->iItem;

    try {
        if (PrepareCategoryAction(header, row)) {
            QueryCategoryTracks([this](api::TrackList tracks) {
                if (tracks.Size() && session.playback) {
                    this->Report(this->session.playback->Play(tracks, 0));
                }
            });
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }

    return 0;
}

LRESULT MainWindow::OnTrackDrag(int, LPNMHDR header, BOOL&) {
    const int row = reinterpret_cast<NMLISTVIEW*>(header)->iItem;
    dragSelection = CollectSelection(row);
    draggedPlaylistRows.clear();

    if (navigation.CanEditPlaylistRows()) {
        for (int selected : trackList.SelectedRows(row)) {
            draggedPlaylistRows.push_back(trackList.SourceRow(selected));
        }
    }

    if (!dragSelection.rows.empty()) {
        dragRow = row;
        dragVersion = trackList.generation;
        SetCapture();
    }

    return 0;
}

void MainWindow::RemoveSelectedRows(int anchor) {
    if (!trackList.window || anchor < 0) {
        return;
    }
    if (!navigation.showQueue) {
        RemovePlaylistRows(anchor);
        return;
    }
    if (!visibleQueue || !session.playback || queueRemoval.Pending()) {
        return;
    }

    std::vector<size_t> positions;
    for (const int row : trackList.SelectedRows(anchor)) {
        positions.push_back(trackList.SourceRow(row));
    }
    const auto result = queueRemoval.Start(*session.playback, *visibleQueue, std::move(positions));
    if (result == MC_OK) {
        trackList.control.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    }
    Report(result);
}

void MainWindow::RemovePlaylistRows(int anchor) {
    if (!navigation.CanEditPlaylistRows() || writePending) {
        return;
    }

    std::vector<size_t> rows;

    for (int row : trackList.SelectedRows(anchor)) {
        rows.push_back(trackList.SourceRow(row));
    }

    if (rows.empty()) {
        return;
    }

    const auto playlist = navigation.selectedPlaylist;
    const auto ticket = collectionTicket;
    library->RemovePlaylistRows(
        *session.musikcore, playlist, rows, [this, playlist, ticket](mc_result result, int64_t, std::string_view) {
            if (result == MC_OK && ticket == collectionTicket && navigation.selectedPlaylist == playlist) {
                pendingPlaylistSelection = std::vector<int64_t> {};
                pendingSelectionPlaylist = playlist;
            }

            this->PlaylistRowsWritten(result, ticket, playlist);
        });
    writePending = true;
}

void MainWindow::MovePlaylistRows(const std::vector<size_t>& rows, size_t destination) {
    if (!navigation.CanEditPlaylistRows() || writePending || rows.empty()) {
        return;
    }

    std::vector<int64_t> entryIds;
    entryIds.reserve(rows.size());

    for (auto row : rows) {
        entryIds.push_back(trackList.window->Result().PlaylistTrackId(row));
    }

    const auto playlist = navigation.selectedPlaylist;
    const auto ticket = collectionTicket;
    library->MovePlaylistRows(*session.musikcore, playlist, rows, destination,
        [this, playlist, ticket, entryIds = std::move(entryIds)](mc_result result, int64_t, std::string_view) mutable {
            if (result == MC_OK && ticket == collectionTicket && navigation.selectedPlaylist == playlist) {
                pendingPlaylistSelection = std::move(entryIds);
                pendingSelectionPlaylist = playlist;
            }

            this->PlaylistRowsWritten(result, ticket, playlist);
        });
    writePending = true;
}

void MainWindow::MoveRow(int from, int to) {
    if (!trackList.window || writePending || from < 0 || to < 0 || size_t(from) >= trackList.window->Result().Size() ||
        size_t(to) >= trackList.window->Result().Size() || from == to)
    {
        return;
    }

    auto source = trackList.SourceRow(from);
    auto target = trackList.SourceRow(to);

    if (navigation.showQueue && visibleQueue) {
        Report(session.playback->Move(*visibleQueue, source, target));
    }
    else if (navigation.CanEditPlaylistRows()) {
        MovePlaylistRows({ source }, target + (target > source ? 1 : 0));
    }
}

void MainWindow::AppendSelection(const PlaylistSelection& selection, const api::PlaylistEntry& playlist) {
    if (!navigation.writable || writePending || !trackList.window || !selection.Accepts(playlist)) {
        return;
    }

    auto tracks = trackList.window->Result().CopyRows(selection.rows.data(), selection.rows.size());
    library->AppendTracksToPlaylist(*session.musikcore, playlist.id, tracks,
        [this, id = playlist.id, ticket = this->collectionTicket](mc_result status, int64_t, std::string_view) {
            this->PlaylistRowsWritten(status, ticket, id);
        });
    writePending = true;
}
