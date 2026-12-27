#include "main-window.h"
#include "app/dialogs/dialogs.h"
#include "app/settings/theme-settings.h"
#include "shared/theme/menu.h"

LRESULT MainWindow::OnLog(WORD, WORD, HWND, BOOL&) {
    session.activityLog.Open(
        m_hWnd, Localize(L"activity_log").c_str(), { Localize(L"copy_action"), Localize(L"select_all") });
    return 0;
}

LRESULT MainWindow::OnView(WORD, WORD id, HWND, BOOL&) {
    if (!library) {
        return 0;
    }

    if (id == IDM_TOGGLE_SEARCH) {
        navigation.sidebar.SetTopIndex(0);
        BeginSearch();
        navigation.search.SetSelAll();
        return 0;
    }

    showGenres = !showGenres;
    LayoutBrowse();
    return 0;
}

LRESULT MainWindow::OnTools(WORD, WORD id, HWND, BOOL&) {
    if (id == IDC_EQUALIZER) {
        if (dock.floating[PaneIndex::Equalizer]) {
            DockFloating(PaneIndex::Equalizer);
        }

        if (frameLayout.tree.Contains(DockItem::Equalizer)) {
            frameLayout.tree.Remove(DockItem::Equalizer);

            if (equalizer) {
                ::DestroyWindow(equalizer);
            }

            equalizer = nullptr;
        }
        else {
            equalizer = CreateDockedEqualizer(*session.musikcore, m_hWnd);

            wtl::Frame::Opaque(equalizer);
            if (equalizer) {
                frameLayout.tree.Move(DockItem::Equalizer, DockItem::Tracks, DockEdge::Bottom);
            }
        }

        CommitDocking();
        return 0;
    }

    HMENU menu = CreatePopupMenu();
    auto button = id == IDC_SETTINGS ? settingsButton.m_hWnd : visualsButton.m_hWnd;

    try {
        if (id == IDC_SETTINGS) {
            AppendMenuW(menu, MF_STRING, IDM_AUDIO_SETTINGS, Localize(L"audio_settings_action").c_str());
            AppendMenuW(menu, MF_STRING, IDM_SERVER_SETTINGS, Localize(L"server_settings_action").c_str());
            AppendMenuW(menu, MF_STRING, IDM_ADVANCED_SETTINGS, Localize(L"advanced_settings_action").c_str());
            AppendMenuW(menu, MF_STRING, IDM_PLUGINS, Localize(L"plugins_action").c_str());
            AppendMenuW(menu, MF_STRING, IDM_REMOTE_LIBRARY, (Localize(L"connections") + L"...").c_str());
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            UINT flags = MF_STRING | (navigation.BrowsingRemote() ? MF_GRAYED : MF_ENABLED);
            AppendMenuW(menu, flags, Folders, Localize(L"music_folders_action").c_str());
            AppendMenuW(menu, flags, Scan, Localize(L"scan_library").c_str());
            AppendMenuW(menu, flags, CancelScan, Localize(L"stop_scan").c_str());
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            HMENU layout = CreatePopupMenu();
            AppendMenuW(
                layout, MF_STRING | (showGenres ? MF_CHECKED : 0), IDM_TOGGLE_GENRES, Localize(L"genre_pane").c_str());
            const wchar_t* paneNames[] { L"show_genres", L"show_artists", L"show_albums" };

            for (int i = 0; i < 3; ++i) {
                if (!frameLayout.tree.Contains(PaneItem(i)) && !dock.floating[i]) {
                    AppendMenuW(layout, MF_STRING, IDM_VIEW_GENRES + i, Localize(paneNames[i]).c_str());
                }
            }

            AppendMenuW(layout, MF_STRING | (frameLayout.sourcesRight ? MF_CHECKED : 0), IDM_DOCK_SOURCES,
                Localize(L"dock_sources_on_right").c_str());
            AppendMenuW(layout, MF_STRING | (frameLayout.playbackTop ? MF_CHECKED : 0), IDM_DOCK_PLAYBACK,
                Localize(L"dock_playback_at_top").c_str());
            AppendMenuW(layout, MF_STRING | (frameLayout.tabsBottom ? MF_CHECKED : 0), IDM_DOCK_TABS,
                Localize(L"dock_tabs_at_bottom").c_str());
            AppendMenuW(layout, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(layout, MF_STRING, IDM_RESET_LAYOUT, Localize(L"reset_layout").c_str());
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(layout), Localize(L"layout").c_str());
            HMENU appearance = CreatePopupMenu();
            const auto mode = wtl::Theme::GetMode();
            AppendMenuW(appearance, MF_STRING | (mode == wtl::Theme::Mode::System ? MF_CHECKED : 0), IDM_THEME_SYSTEM,
                Localize(L"use_windows_setting").c_str());
            AppendMenuW(appearance, MF_STRING | (mode == wtl::Theme::Mode::Light ? MF_CHECKED : 0), IDM_THEME_LIGHT,
                Localize(L"light").c_str());
            AppendMenuW(appearance, MF_STRING | (mode == wtl::Theme::Mode::Dark ? MF_CHECKED : 0), IDM_THEME_DARK,
                Localize(L"dark").c_str());
            AppendMenuW(appearance, MF_STRING | (mode == wtl::Theme::Mode::GruvboxDarkMedium ? MF_CHECKED : 0),
                IDM_THEME_GRUVBOX, Localize(L"gruvbox_dark_medium").c_str());
            AppendMenuW(appearance, MF_SEPARATOR, 0, nullptr);
            if (frame.AcrylicAvailable()) {
                AppendMenuW(appearance, MF_STRING | (AcrylicEnabled() ? MF_CHECKED : 0), IDM_ACRYLIC,
                    Localize(L"acrylic_panels").c_str());
            }
            AppendMenuW(appearance, MF_STRING | (TransportControlsFlipped() ? MF_CHECKED : 0),
                IDM_FLIP_TRANSPORT_CONTROLS, Localize(L"flip_transport_controls").c_str());
            AppendMenuW(appearance, MF_STRING | (PeakMeterColorsEnabled() ? MF_CHECKED : 0), IDM_PEAK_METER_COLORS,
                Localize(L"peak_meter_colors").c_str());
            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(appearance), Localize(L"appearance").c_str());
            this->tray.AppendSettings(menu);
            HMENU languages = CreatePopupMenu();
            availableLocales = api::ReadLocales();
            std::sort(availableLocales.begin(), availableLocales.end());
            const auto selectedLocale = api::ReadSelectedLocale();

            for (size_t i = 0; i < availableLocales.size() && i <= IDM_LANGUAGE_LAST - IDM_LANGUAGE_FIRST; ++i) {
                auto localeName = wtl::Wide(availableLocales[i]);
                std::replace(localeName.begin(), localeName.end(), L'_', L'-');
                wchar_t nativeName[LOCALE_NAME_MAX_LENGTH * 4] {};

                if (!GetLocaleInfoEx(localeName.c_str(), LOCALE_SNATIVEDISPLAYNAME, nativeName, std::size(nativeName)))
                {
                    wcsncpy_s(nativeName, localeName.c_str(), _TRUNCATE);
                }

                AppendMenuW(languages, MF_STRING | (availableLocales[i] == selectedLocale ? MF_CHECKED : 0),
                    IDM_LANGUAGE_FIRST + i, nativeName);
            }

            AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(languages), Localize(L"language").c_str());
            AppendMenuW(menu, MF_STRING, IDM_ACTIVITY_LOG, Localize(L"activity_log").c_str());
            if (this->tray.CloseToTray()) {
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, IDM_EXIT, Localize(L"exit").c_str());
            }
        }
        else {
            const auto visualizers = api::ListVisualizers(*session.musikcore);

            if (visualizers.size() == 1) {
                Report(api::ShowVisualizer(*session.musikcore, 0));
                DestroyMenu(menu);
                return 0;
            }

            int index = 0;

            for (const auto& name : visualizers) {
                AppendMenuW(menu, MF_STRING, ++index, wtl::Wide(name).c_str());
            }
        }

        RECT rect {};
        ::GetWindowRect(button, &rect);
        const bool settings = id == IDC_SETTINGS;
        const bool above = settings ? frameLayout.tabsBottom : !frameLayout.playbackTop;
        const UINT flags =
            TPM_RETURNCMD | (settings ? TPM_RIGHTALIGN : TPM_LEFTALIGN) | (above ? TPM_BOTTOMALIGN : TPM_TOPALIGN);
        const int command = wtl::Theme::TrackMenu(
            menu, flags, settings ? rect.right : rect.left, above ? rect.top : rect.bottom, m_hWnd);
        if (command && id == IDC_SETTINGS) {
            PostMessage(WM_COMMAND, command);
        }
        else if (command) {
            Report(api::ShowVisualizer(*session.musikcore, command - 1));
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }

    DestroyMenu(menu);
    return 0;
}

LRESULT MainWindow::OnLanguage(WORD, WORD id, HWND, BOOL&) {
    const size_t index = id - IDM_LANGUAGE_FIRST;

    if (index >= availableLocales.size()) {
        return 0;
    }

    auto result = api::SelectLocale(availableLocales[index]);

    if (result != MC_OK) {
        this->Report(result);
        return 0;
    }

    ::MessageBoxW(
        this->m_hWnd, Localize(L"restart_to_apply_language").c_str(), L"musikcube", MB_OK | MB_ICONINFORMATION);
    return 0;
}

LRESULT MainWindow::OnSettings(WORD, WORD id, HWND, BOOL&) {
    if (id == IDM_PLUGINS) {
        ConfigurePlugins(*session.musikcore, m_hWnd);
    }
    else if (id == IDM_SERVER_SETTINGS) {
        ServerSettings(*session.musikcore, m_hWnd);
    }
    else if (id == IDM_ADVANCED_SETTINGS) {
        AdvancedSettings(*session.musikcore, m_hWnd);
    }
    else {
        AudioSettings(*session.musikcore, m_hWnd);
    }

    return 0;
}

LRESULT MainWindow::OnScan(WORD, WORD, HWND, BOOL&) {
    Report(session.indexer->Schedule(MC_INDEXER_SCAN_LOCAL));
    return 0;
}

LRESULT MainWindow::OnCancelScan(WORD, WORD, HWND, BOOL&) {
    Report(session.indexer->Cancel());
    return 0;
}

LRESULT MainWindow::OnContextMenu(UINT, WPARAM control, LPARAM coordinates, BOOL&) {
    if (!library) {
        return 0;
    }

    POINT point { GET_X_LPARAM(coordinates), GET_Y_LPARAM(coordinates) };
    const bool keyboard = point.x == -1 && point.y == -1;
    try {
        if ((HWND) control == navigation.sidebar) {
            ShowSidebarMenu(point, keyboard);
        }
        else if ((HWND) control == trackList.control.m_hWnd && trackList.window && session.playback) {
            ShowTrackMenu(point, keyboard);
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }
    return 0;
}

void MainWindow::ShowSidebarMenu(POINT point, bool keyboard) {
    int row = navigation.sidebar.GetCurSel();
    if (keyboard) {
        RECT r {};
        if (row < 0 || navigation.sidebar.GetItemRect(row, &r) == LB_ERR) {
            return;
        }
        point = { r.left + 12, r.bottom };
        navigation.sidebar.ClientToScreen(&point);
    }
    else {
        POINT local = point;
        navigation.sidebar.ScreenToClient(&local);
        row = SidebarRowAt(local);
    }
    if (row < 0 || size_t(row) >= navigation.sidebarRows.size()) {
        return;
    }

    const auto ticket = collectionTicket;
    if (row == Navigation::NowPlayingRow) {
        if (!session.playback || queueRemoval.Pending()) {
            return;
        }
        auto queue = session.playback->Queue();
        if (!queue || !queue->Size()) {
            return;
        }
        HMENU popup = CreatePopupMenu();
        constexpr int ClearQueue = 1;
        AppendMenuW(popup, MF_STRING, ClearQueue, Localize(L"clear_queue").c_str());
        const auto command = wtl::Theme::TrackMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, m_hWnd);
        DestroyMenu(popup);
        if (command == ClearQueue && ticket == collectionTicket && !closing) {
            auto current = session.playback->Queue();
            Report(current && current->SameEntries(*queue) ? session.playback->ClearQueue() : MC_ERROR_STALE_SNAPSHOT);
        }
        return;
    }

    const int index = navigation.PlaylistIndex(row);
    const bool edit = navigation.writable && !writePending;
    const bool enqueue = index >= 0 && CanQueueSelection();
    if (!enqueue && (!edit || (index < 0 && !navigation.CanAddPlaylist(row)))) {
        return;
    }

    const auto source = navigation.SourceAt(row);
    const auto target = index < 0 ? 0 : navigation.playlists[index].id;
    HMENU popup = CreatePopupMenu();
    if (index < 0) {
        AddPlaylistMenu(popup);
    }
    else if (enqueue) {
        AppendMenuW(popup, MF_STRING, IDM_QUEUE_PLAYLIST, Localize(L"add_to_queue").c_str());
    }
    if (index >= 0 && edit) {
        if (enqueue) {
            AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        }
        if (navigation.playlists[index].kind == MC_PLAYLIST_SMART) {
            if (navigation.CanEditSmartPlaylists()) {
                AppendMenuW(popup, MF_STRING, IDM_EDIT_SMART_PLAYLIST, Localize(L"edit_rules_action").c_str());
            }
            if (target == navigation.selectedPlaylist && trackList.window) {
                AppendMenuW(popup, MF_STRING, IDM_COPY_PLAYLIST, Localize(L"copy_playlist_action").c_str());
            }
        }
        AppendMenuW(popup, MF_STRING, IDM_RENAME_PLAYLIST, Localize(L"rename_playlist_action").c_str());
        AppendMenuW(popup, MF_STRING, IDM_DELETE_PLAYLIST, Localize(L"delete_playlist_action").c_str());
    }

    const auto command = wtl::Theme::TrackMenu(popup, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, m_hWnd);
    DestroyMenu(popup);
    if (!command || closing || ticket != collectionTicket || (target && !navigation.FindPlaylist(target))) {
        return;
    }
    if (command == IDM_QUEUE_PLAYLIST) {
        QueuePlaylist(target);
    }
    else if (command == IDM_CREATE_PLAYLIST) {
        BeginPlaylistEdit(-1, 0, source);
    }
    else if (command == IDM_CREATE_SMART_PLAYLIST) {
        EditSmartPlaylist(0, source);
    }
    else {
        PlaylistCommand(command, target, row);
    }
}

void MainWindow::ShowTrackMenu(POINT point, bool keyboard) {
    int row = trackList.control.GetNextItem(-1, LVNI_FOCUSED | LVNI_SELECTED);
    if (keyboard) {
        if (row < 0) {
            row = trackList.control.GetNextItem(-1, LVNI_SELECTED);
        }
        RECT r {};
        if (row < 0 || !trackList.control.GetItemRect(row, &r, LVIR_BOUNDS)) {
            return;
        }
        point = { r.left + 12, r.bottom };
        trackList.control.ClientToScreen(&point);
    }
    else {
        LVHITTESTINFO hit {};
        hit.pt = point;
        trackList.control.ScreenToClient(&hit.pt);
        row = trackList.control.SubItemHitTest(&hit);
    }

    const auto& tracks = trackList.window->Result();
    if (row < 0 || size_t(row) >= tracks.Size()) {
        return;
    }
    if (!trackList.control.GetItemState(row, LVIS_SELECTED)) {
        trackList.control.SetItemState(-1, 0, LVIS_SELECTED | LVIS_FOCUSED);
        trackList.control.SetItemState(row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        trackList.control.SetSelectionMark(row);
    }

    const auto revision = trackList.generation;
    const auto selection = CollectSelection(row);
    const bool single = selection.rows.size() == 1;
    const bool queue = navigation.showQueue;
    if (queue && !visibleQueue) {
        return;
    }
    const bool editable = queue ? !queueRemoval.Pending() : navigation.CanEditPlaylistRows() && !writePending;
    const auto index = trackList.SourceRow(row);
    const bool playable = !queue || session.playback->Status().destination == MC_PLAYBACK_DESTINATION_REMOTE ||
        (tracks.Id(index) && tracks.Ref(index).GetLibrary().GetStatus().state == MC_LIBRARY_CONNECTED);

    std::vector<api::PlaylistEntry> targets;
    if (navigation.writable && !writePending) {
        for (const auto& entry : navigation.playlists) {
            if (selection.Accepts(entry)) {
                targets.push_back(entry);
            }
        }
    }

    HMENU menu = CreatePopupMenu();
    enum TrackAction { PlayTrack = 1, PlayNext, Enqueue, RemoveTrack, MoveUp, MoveDown, FirstPlaylist = 1000 };
    if (single && playable) {
        AppendMenuW(menu, MF_STRING, PlayTrack, Localize(L"play").c_str());
    }
    if (!queue && CanQueueSelection()) {
        AppendMenuW(menu, MF_STRING, PlayNext, Localize(L"play_next").c_str());
        AppendMenuW(menu, MF_STRING, Enqueue, Localize(L"add_to_queue").c_str());
    }
    if (!targets.empty()) {
        HMENU submenu = CreatePopupMenu();
        for (size_t i = 0; i < targets.size(); ++i) {
            AppendMenuW(submenu, MF_STRING, FirstPlaylist + i, wtl::Wide(targets[i].name).c_str());
        }
        AppendMenuW(menu, MF_POPUP, (UINT_PTR) submenu, Localize(L"add_to_playlist").c_str());
    }

    if (editable) {
        if (GetMenuItemCount(menu)) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        }
        if (single && trackList.manualColumn < 0) {
            if (row > 0) {
                AppendMenuW(menu, MF_STRING, MoveUp, Localize(L"move_up").c_str());
            }
            if (size_t(row + 1) < tracks.Size()) {
                AppendMenuW(menu, MF_STRING, MoveDown, Localize(L"move_down").c_str());
            }
        }
        AppendMenuW(
            menu, MF_STRING, RemoveTrack, Localize(queue ? L"remove_from_queue" : L"remove_from_playlist").c_str());
    }

    const auto action = GetMenuItemCount(menu)
        ? wtl::Theme::TrackMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, m_hWnd)
        : 0;
    DestroyMenu(menu);
    if (!action || closing || revision != trackList.generation || !trackList.window) {
        return;
    }

    if (action >= FirstPlaylist && size_t(action - FirstPlaylist) < targets.size()) {
        AppendSelection(selection, targets[action - FirstPlaylist]);
    }
    else if (action == PlayTrack) {
        PlaySelection();
    }
    else if (action == PlayNext || action == Enqueue) {
        QueueSelection(selection, action == PlayNext ? MC_PLAYBACK_TRACK_PLAY_NEXT : MC_PLAYBACK_TRACK_APPEND);
    }
    else if (action == RemoveTrack) {
        RemoveSelectedRows(row);
    }
    else if (action == MoveUp || action == MoveDown) {
        MoveRow(row, action == MoveUp ? row - 1 : row + 1);
    }
}

LRESULT MainWindow::OnFolders(WORD, WORD, HWND, BOOL&) {
    ManageFolders(m_hWnd, *session.indexer);
    return 0;
}
