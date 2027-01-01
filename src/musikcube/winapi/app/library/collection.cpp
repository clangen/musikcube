#include "app/main-window.h"

void MainWindow::EnableLibraryControls(bool enabled) {
    // Use the pane definitions so detached windows follow the same state
    // as docked panes. The tabs and connection manager stay usable.
    for (int pane = 0; pane < PaneIndex::Count; ++pane) {
        // The transport belongs to the playback session, which can keep
        // playing a different library while the selected tab is offline.
        if (pane == PaneIndex::Playback) {
            continue;
        }

        if (dock.floating[pane]) {
            ::ShowWindow(dock.floating[pane]->window, enabled ? SW_SHOWNOACTIVATE : SW_HIDE);
        }

        for (HWND window : PaneChildren(pane)) {
            if (window) {
                ::EnableWindow(window, enabled);
            }
        }
    }

    for (HWND window : { navigation.sidebar.m_hWnd, navigation.search.m_hWnd, trackList.control.m_hWnd, eqButton.m_hWnd,
             scan.m_hWnd, cancelScan.m_hWnd })
    {
        ::EnableWindow(window, enabled);
    }
}

void MainWindow::SaveLibraryView() {
    // Connections already points at the incoming tab. Navigation still
    // identifies the outgoing one. Skip offline tabs so a failed retry
    // cannot overwrite the last connected view with empty lists.
    if (library) {
        navigation.RememberTabView();
        auto& view = savedViews[navigation.BrowsedLibrary()];
        view.uuid = std::move(libraryUuid);
        view.sources = std::move(navigation.sourceEntries);
        view.playlists = std::move(navigation.playlists);
        view.categories = categories.TakeView();
        view.tracks = trackList.SaveView(navigation.showQueue);
        view.playlist = navigation.selectedPlaylist;
        view.playlistInCombinedList = navigation.playlistInCombinedList;
        view.search = navigation.SearchText();
        view.searchOrigin = navigation.searchOrigin;
    }
}

void MainWindow::RestoreLibraryView() {
    auto saved = savedViews.extract(navigation.BrowsedLibrary());
    // A server can switch databases while its tab is disconnected. Source
    // and playlist IDs from the old database have no meaning in the new one.
    if (saved && saved.mapped().uuid != libraryUuid) {
        navigation.ForgetSource(navigation.BrowsedLibrary());
        saved = {};
    }
    if (!saved) {
        navigation.RestoreTabView(0);
        trackList.RestoreView({}, navigation.showQueue);
        return;
    }

    // Populate the sidebar before its first paint. The two remote reads
    // below can finish several frames apart, even on a fast connection.
    auto& view = saved.mapped();
    navigation.sourceEntries = std::move(view.sources);
    navigation.playlists = std::move(view.playlists);

    // Restore the saved filter without starting a new edit.
    navigation.search.SetWindowText(view.search.c_str());
    navigation.searchOrigin = view.searchOrigin;

    const auto source = navigation.SelectedSource();
    navigation.RestoreTabView(view.playlist, view.playlistInCombinedList);
    const bool sameSource = source == navigation.SelectedSource();
    if (sameSource) {
        categories.RestoreView(std::move(view.categories));
    }
    if (!sameSource || view.playlist != navigation.selectedPlaylist) {
        view.tracks.position = {};
        view.tracks.manualColumn = -1;
    }
    trackList.RestoreView(view.tracks, navigation.showQueue);
}

void MainWindow::LoadCollection() {
    if (navigation.editingSearch) {
        navigation.sidebar.SetFocus();
    }
    this->pendingRefresh = {};
    SaveLibraryView();
    previousAllTracks.reset();

    // Invalidate every outstanding read before releasing the previous view.
    // A queued page, search or playlist reply must not refill an offline tab.
    const auto ticket = ++collectionTicket;
    ++playlistTicket;
    KillTimer(CategoryRetryTimer);
    ResetTrackSearch();
    categories.Reset();
    categorySelectionChanges = {};

    // RefreshQueue checks whether the playback destination still has the
    // same entries. Keep the list and its selection intact when it does.
    if (!navigation.showQueue || !connections->Ready()) {
        ClearDisplayedResult();
        visibleQueue.reset();
        selectCurrentQueueRow = false;
    }
    queueRemoval = {};
    library.reset();

    if (navigation.playlistEditor) {
        FinishPlaylistEdit(false);
    }

    navigation.selectedPlaylist = 0;
    navigation.showQueue = false;
    navigation.sourceEntries.clear();
    navigation.playlists.clear();
    navigation.writable = navigation.smartPlaylists = false;
    navigation.Browse(connections->Active());
    SyncLibraryTabs();

    if (!connections->Ready()) {
        navigation.sidebar.ResetContent();
        navigation.sidebarRows.clear();
        PositionSearch();
        EnableLibraryControls(false);
        LayoutBrowse();
        return;
    }

    library = session.musikcore->GetLibrary();
    if (!library) {
        throw std::runtime_error("Library unavailable");
    }

    auto libraryStatus = library->GetStatus();
    libraryUuid = std::move(libraryStatus.uuid);
    const auto capabilities = libraryStatus.capabilities;
    navigation.writable = (capabilities & MC_LIBRARY_CAPABILITY_WRITE) != 0;
    navigation.smartPlaylists = (capabilities & MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS) != 0;
    this->categories.Bind(
        *this->session.musikcore, *this->library,
        [this](mc_result error) {
            this->Report(error);
        },
        [this] {
            this->SetTimer(CategoryRetryTimer, CategoryRetryMs);
        },
        [this](CategoryField field) {
            this->QueueCategorySelection(field, -1);
        });
    EnableLibraryControls(true);
    RestoreLibraryView();
    if (const auto desired = navigation.SelectedSource()) {
        library->SelectSources({ *desired });
    }
    else {
        library->ClearScope();
    }

    RebuildSidebar();
    LayoutBrowse();
    UpdatePlayback();
    ReadCover();
    // Queue playlist metadata before the source rows become clickable.
    RefreshPlaylists();
    library->ListSources(
        *session.musikcore, [this, ticket](mc_result result, std::vector<api::SourceEntry> entries, std::string_view) {
            if (closing || ticket != collectionTicket) {
                return;
            }

            if (result != MC_OK) {
                Report(result);
                return;
            }

            decltype(navigation.sourceEntries) sources;
            sources.reserve(entries.size());
            for (const auto& entry : entries) {
                sources.emplace_back(entry.id, wtl::Wide(entry.label));
            }

            navigation.sourceEntries = std::move(sources);
            RebuildSidebar();
            LayoutBrowse();
        });
    if (this->navigation.showQueue || this->navigation.selectedPlaylist) {
        this->RefreshCategories();
        this->ReloadRows(QueueRefresh::TabChange);
    }
    else {
        this->ResolveCategoryFilters();
    }
}
