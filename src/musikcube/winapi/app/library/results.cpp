#include "app/main-window.h"

void MainWindow::RefreshTracks(int64_t revealTrack, TrackRefresh reason) {
    if (!library || !session.musikcore || navigation.showQueue || navigation.selectedPlaylist) {
        return;
    }

    trackResultReady = false;
    auto text = wtl::Utf8(navigation.SearchText());

    // The previous query may finish after this one. Only the newest result
    // can replace the list or reveal a track in the current selection.
    auto version = ++trackList.generation;

    try {
        api::TrackSearch query;
        query.filter.trackFilter = text;
        query.order = trackList.order;
        query.filter.selections = categories.EffectiveSelections(categories.constraints);

        library->OpenTrackSearch(*session.musikcore, query,
            [this, version, revealTrack, reason](mc_result result, api::TrackList found, std::string_view) {
                if (version != trackList.generation) {
                    return;
                }

                if (reason == TrackRefresh::ScanProgress) {
                    /* the previous result stays usable if this read fails or
                    the user selected a row while it was loading. */
                    this->trackResultReady = true;
                    if (result == MC_OK && this->trackList.control.GetSelectedCount()) {
                        return;
                    }
                }
                if (result != MC_OK) {
                    Report(result);
                    FinishSourceRefresh(revealTrack);
                    return;
                }

                const bool reverseSearch = trackList.reverseOrder && trackList.sortColumn != 0;

                if (!reverseSearch) {
                    SetResult(std::move(found), revealTrack);
                    FinishSourceRefresh(revealTrack);
                    return;
                }

                std::vector<int64_t> ids;
                ids.reserve(found.Size());

                for (size_t i = 0; i < found.Size(); ++i) {
                    ids.push_back(found.Id(i));
                }

                std::reverse(ids.begin(), ids.end());
                SetResult(library->MakeTrackList(ids.data(), ids.size()), revealTrack);
                FinishSourceRefresh(revealTrack);
            });
    }
    catch (const api::Error& error) {
        if (reason == TrackRefresh::ScanProgress) {
            this->trackResultReady = true;
        }
        Report(error.Result());
        FinishSourceRefresh(revealTrack);
    }
}

void MainWindow::RefreshPlaylists() {
    if (!library || !session.musikcore) {
        return;
    }

    try {
        auto ticket = ++playlistTicket;

        // A separate handle shares the remote session but has no source filter.
        // One async read covers every source without interrupting track requests.
        const auto remote = !this->connections->ActiveIsLocal();
        const auto source = remote ? std::nullopt : navigation.SelectedSource();
        auto complete = [this, ticket, source](
                            mc_result result, std::vector<api::PlaylistEntry> entries, std::string_view) {
            if (closing || ticket != playlistTicket) {
                return;
            }

            if (navigation.playlistEditor) {
                return;
            }

            if (result != MC_OK) {
                Report(result);
                return;
            }

            navigation.UpdatePlaylists(std::move(entries), source);

            if (navigation.selectedPlaylist && !navigation.FindPlaylist(navigation.selectedPlaylist)) {
                ClearDisplayedResult();
                navigation.selectedPlaylist = 0;
                navigation.search.EnableWindow(TRUE);
                this->RefreshTracks();
                LayoutBrowse();
            }

            RebuildSidebar();
        };
        if (remote) {
            connections->OpenRemoteLibrary().ListPlaylists(*session.musikcore, std::move(complete));
        }
        else {
            library->ListPlaylists(*session.musikcore, std::move(complete));
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }
}

void MainWindow::OpenSelectedPlaylist() {
    auto version = ++trackList.generation;

    try {
        library->OpenPlaylist(*session.musikcore, navigation.selectedPlaylist,
            [this, version](mc_result result, api::TrackList found, std::string_view) {
                if (version != trackList.generation) {
                    return;
                }

                if (result != MC_OK) {
                    Report(result);
                    return;
                }

                SetResult(std::move(found));
            });
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }
}

void MainWindow::RefreshQueue(QueueRefresh reason) {
    try {
        auto queue = session.playback->Queue();

        if (queue) {
            if (reason != QueueRefresh::Reload && this->visibleQueue && this->trackList.window &&
                this->visibleQueue->SameEntries(*queue))
            {
                const bool currentChanged = visibleQueue->CurrentIndex() != queue->CurrentIndex();
                visibleQueue = std::move(queue);

                if (currentChanged) {
                    trackList.control.Invalidate(FALSE);
                }

                if (reason == QueueRefresh::Scan || reason == QueueRefresh::Rating) {
                    this->trackList.window->Clear();
                    if (this->trackList.manualColumn >= 0) {
                        /* keep the displayed permutation until its replacement is ready. */
                        ++this->trackList.generation;
                        this->SortResult(0);
                    }
                    else {
                        this->RequestVisible();
                    }
                }
                if (reason == QueueRefresh::Scan) {
                    this->ResetSummary();
                    this->ReadSummaryPage();
                }
                SelectCurrentQueueRow();
                return;
            }

            if (reason == QueueRefresh::TabChange) {
                // A server can control its own queue. Never carry selected
                // row numbers over to a different playback destination.
                ClearDisplayedResult();
                selectCurrentQueueRow = true;
            }
            ++trackList.generation;
            visibleQueue = std::move(queue);
            SetResult(visibleQueue->Tracks());
        }
        else {
            ++trackList.generation;
            visibleQueue.reset();
            ResetSummary();
            trackList.window.reset();
            trackList.sortedRows = {};
            trackList.UpdateSortHeader(trackList.manualColumn, trackList.manualDescending);
            trackList.control.SetItemCountEx(0, 0);
            status.SetWindowText(L"Queue is empty");
        }
    }
    catch (const api::Error& error) {
        if (reason == QueueRefresh::TabChange) {
            ClearDisplayedResult();
            visibleQueue.reset();
        }
        Report(error.Result());
    }
}

bool MainWindow::ShowingAllTracks() const {
    return !navigation.showQueue && !navigation.selectedPlaylist && !navigation.SelectedSource() &&
        !searchRefreshPending && !navigation.search.GetWindowTextLength() && categories.constraints.empty() &&
        !categories.HasNameFilter(CategoryField::Genre) && !categories.HasNameFilter(CategoryField::Artist) &&
        !categories.HasNameFilter(CategoryField::Album) && trackResultReady && trackList.window;
}

void MainWindow::ClearDisplayedResult() {
    trackList.CancelScrollRestore();
    pendingPlaylistSelection.reset();
    pendingSelectionPlaylist = 0;
    pendingSourceRefresh = false;
    ++trackList.generation;
    ResetSummary();
    trackList.window.reset();
    trackResultReady = false;
    trackList.sortedRows = {};
    trackList.control.SetItemCountEx(0, 0);
    status.SetWindowText(L"");
}

void MainWindow::ResetSummary() {
    KillTimer(SummaryRetryTimer);

    if (session.musikcore) {
        const auto digits = this->summary.MinuteDigits();
        summary.Reset(*session.musikcore);
        if (digits != this->summary.MinuteDigits()) {
            this->MeasureTrackColumns();
        }
    }
}

void MainWindow::FinishSourceRefresh(int64_t revealTrack) {
    if (!pendingSourceRefresh) {
        return;
    }

    pendingSourceRefresh = false;
    RefreshCategories(false, revealTrack);
    RefreshPlaylists();
}

void MainWindow::SetResult(api::TrackList found, int64_t revealTrack) {
    this->InstallResult(std::move(found));
    this->SortResult(revealTrack);
}

void MainWindow::SortResult(int64_t revealTrack) {
    const bool manual = navigation.showQueue || navigation.selectedPlaylist;
    trackList.ApplySort(
        *session.musikcore, manual,
        [this](std::vector<int64_t> ids) {
            InstallResult(library->MakeTrackList(ids.data(), ids.size()));
        },
        [this](mc_result error) {
            Report(error);
        },
        [this, revealTrack] {
            trackResultReady = true;
            RestorePlaylistSelection();
            SelectCurrentQueueRow();

            if (revealTrack && transport.hasActiveTrack && revealTrack == transport.playingId) {
                RevealTrackRow(revealTrack);
            }

            RevealStartupTrack();
        });
}

void MainWindow::RevealStartupTrack() {
    if (!revealStartupTrack || !trackResultReady || !trackList.window || navigation.showQueue ||
        navigation.selectedPlaylist || !transport.hasActiveTrack || !transport.playingId)
    {
        return;
    }

    CancelStartupReveal();

    if (!RevealTrackRow(transport.playingId) && navigation.SelectedSource()) {
        RevealPlayingTrack();
        return;
    }

    categories.RevealCategories({ transport.playingGenre, transport.playingArtist, transport.playingAlbum });
}

bool MainWindow::RevealTrackRow(int64_t id) {
    const auto& result = trackList.window->Result();

    for (int row = 0; row < trackList.control.GetItemCount(); ++row) {
        if (result.Id(row) == id) {
            trackList.control.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
            trackList.control.SetItemState(row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            trackList.control.SetSelectionMark(row);
            trackList.control.EnsureVisible(row, FALSE);
            RequestVisible();

            return true;
        }
    }

    return false;
}

void MainWindow::SelectCurrentQueueRow() {
    if (!navigation.showQueue || !selectCurrentQueueRow || !visibleQueue || !trackList.window) {
        return;
    }

    if (trackList.control.GetSelectedCount() > 0) {
        selectCurrentQueueRow = false;
        return;
    }

    const auto current = visibleQueue->CurrentIndex();

    if (current >= visibleQueue->Size()) {
        return;
    }

    for (int row = 0; row < trackList.control.GetItemCount(); ++row) {
        if (trackList.SourceRow(row) == current) {
            selectCurrentQueueRow = false;
            trackList.control.SetItemState(row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            trackList.control.SetSelectionMark(row);
            trackList.control.EnsureVisible(row, FALSE);
            return;
        }
    }
}

void MainWindow::RestorePlaylistSelection() {
    if (!pendingPlaylistSelection || !trackList.window || navigation.selectedPlaylist != pendingSelectionPlaylist) {
        return;
    }

    auto ids = std::move(*pendingPlaylistSelection);
    pendingPlaylistSelection.reset();
    pendingSelectionPlaylist = 0;
    std::unordered_set<int64_t> selected(ids.begin(), ids.end());
    trackList.control.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    int first = -1;

    for (size_t row = 0; row < trackList.window->Result().Size(); ++row) {
        auto source = trackList.SourceRow(row);
        auto id = trackList.window->Result().PlaylistTrackId(source);

        if (id > 0 && selected.count(id)) {
            trackList.control.SetItemState(static_cast<int>(row), LVIS_SELECTED, LVIS_SELECTED);

            if (first < 0) {
                first = static_cast<int>(row);
            }
        }
    }

    if (first >= 0) {
        trackList.control.SetItemState(first, LVIS_FOCUSED, LVIS_FOCUSED);
        trackList.control.SetSelectionMark(first);
        trackList.control.EnsureVisible(first, FALSE);
    }
}

void MainWindow::InstallResult(api::TrackList found) {
    trackResultReady = false;
    trackList.sortedRows = {};
    ResetSummary();
    auto count = found.Size();
    trackList.Install(*session.musikcore, std::move(found), [this](mc_result error) {
        Report(error);
    });
    status.SetWindowText(summary.Caption(count).c_str());

    // Submit the visible page before lower-priority category and playlist work.
    auto result = trackList.LoadVisible();

    if (result != MC_OK && result != MC_ERROR_BUSY && result != MC_ERROR_QUEUE_FULL) {
        Report(result);
    }

    RequestVisible();
    if (count) {
        ReadSummaryPage();
    }
}

void MainWindow::ReadSummaryPage() {
    if (!trackList.window) {
        return;
    }

    // Each page completes asynchronously. Keep one read in flight and
    // wait only when the SDK can't accept another request.
    try {
        const auto digits = this->summary.MinuteDigits();
        summary.Read(*session.musikcore, trackList.window->Result(), [this, digits](bool complete) {
            if (digits != this->summary.MinuteDigits()) {
                this->MeasureTrackColumns();
            }
            if (!complete) {
                ReadSummaryPage();
            }
            else if (trackList.window) {
                status.SetWindowText(summary.Caption(trackList.window->Result().Size()).c_str());
            }
        });
    }
    catch (const api::Error& error) {
        if (error.Result() == MC_ERROR_BUSY || error.Result() == MC_ERROR_QUEUE_FULL) {
            SetTimer(SummaryRetryTimer, SummaryRetryMs);
        }
    }
}
