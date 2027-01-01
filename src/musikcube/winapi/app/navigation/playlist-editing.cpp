#include "app/main-window.h"
#include "shared/controls/inline-editor.h"
#include "app/dialogs/dialogs.h"
#include "app/dialogs/smart-playlist.h"

void MainWindow::AddPlaylistMenu(HMENU menu) const {
    AppendMenuW(menu, MF_STRING, IDM_CREATE_PLAYLIST, Localize(L"new_playlist_action").c_str());
    if (navigation.CanEditSmartPlaylists()) {
        AppendMenuW(menu, MF_STRING, IDM_CREATE_SMART_PLAYLIST, Localize(L"new_smart_playlist_action").c_str());
    }
}

void MainWindow::OpenSavedPlaylist(int64_t id, std::optional<int32_t> source) {
    if (source) {
        navigation.ExpandSource(*source);
    }
    if (source && navigation.SelectedSource() && navigation.SelectedSource() != source) {
        library->SelectSources({ *source });
        navigation.SelectSource(source);
        categories.constraints.clear();
        categories.ClearFilters();
        ++categories.categoryGeneration;
    }

    ClearDisplayedResult();
    visibleQueue.reset();
    navigation.showQueue = false;
    navigation.playlistInCombinedList = id == navigation.selectedPlaylist && navigation.playlistInCombinedList;
    navigation.selectedPlaylist = id;
    trackList.manualColumn = -1;
    RefreshPlaylists();
    OpenSelectedPlaylist();
    LayoutBrowse();
}

void MainWindow::EditSmartPlaylist(int64_t id, std::optional<int32_t> source) {
    if (!library || !navigation.CanEditSmartPlaylists()) {
        return;
    }

    const auto current = [this, ticket = collectionTicket] {
        return !closing && ticket == collectionTicket;
    };

    try {
        auto result = SmartPlaylistDialog(m_hWnd, *session.musikcore, navigation.sourceEntries, id, source, current);
        if (result.id && current()) {
            OpenSavedPlaylist(result.id, result.sourceId);
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }
}

void MainWindow::CopyPlaylist(int64_t id) {
    auto entry = navigation.FindPlaylist(id);
    if (!entry || navigation.selectedPlaylist != id || !trackList.window) {
        return;
    }

    const auto ticket = collectionTicket;
    const auto generation = trackList.generation;
    auto name = PlaylistName(m_hWnd, wtl::Wide(entry->name) + L" " + Localize(L"playlist_copy"));
    if (!name || closing || ticket != collectionTicket || generation != trackList.generation || !trackList.window) {
        return;
    }

    // Freeze the open result, including the exact membership from when it was evaluated.
    library->SavePlaylist(*session.musikcore, 0, wtl::Utf8(*name), trackList.window->Result(),
        [this, ticket](mc_result result, int64_t saved, std::string_view) {
            if (!closing && ticket == collectionTicket) {
                if (result == MC_OK) {
                    OpenSavedPlaylist(saved, {});
                }
                else {
                    Report(result);
                }
            }
        });
}

void MainWindow::PlaylistRowsWritten(mc_result result, unsigned ticket, int64_t playlist) {
    this->writePending = false;
    if (this->closing) {
        return;
    }
    if (result != MC_OK) {
        this->Report(result);
    }
    else if (ticket == this->collectionTicket) {
        /* older servers may only acknowledge the write. */
        this->pendingRefresh.PlaylistChanged(playlist, this->navigation.selectedPlaylist);
    }
}

// Local playlist reads are filtered by the active source. Keep edits to
// other branches in the cached list, even if the user has switched tabs.
api::PlaylistWriteCompletion MainWindow::PlaylistEditCompletion(mc_playlist_event_type type, api::PlaylistEntry edit) {
    return [this, ticket = collectionTicket, owner = this->navigation.BrowsedLibrary(),
               local = this->connections->ActiveIsLocal(), uuid = libraryUuid, type,
               edit = std::move(edit)](mc_result result, int64_t id, std::string_view) mutable {
        if (closing) {
            return;
        }
        if (type == MC_PLAYLIST_CREATED) {
            edit.id = id;
        }
        if (ticket != collectionTicket) {
            // Remote tabs always reload the entire playlist list.
            if (!local || result != MC_OK) {
                return;
            }
            if (auto saved = savedViews.find(owner); saved != savedViews.end() && saved->second.uuid == uuid) {
                auto& view = saved->second;
                Navigation::ApplyPlaylistEdit(view.playlists, type, edit);
                if (type == MC_PLAYLIST_DELETED && view.playlist == edit.id) {
                    view.playlist = 0;
                    view.tracks.position = {};
                    view.tracks.manualColumn = -1;
                }
                return;
            }
            if (this->navigation.BrowsedLibrary() != owner || libraryUuid != uuid) {
                return;
            }
        }
        if (result == MC_OK) {
            Navigation::ApplyPlaylistEdit(navigation.playlists, type, edit);
            if (type == MC_PLAYLIST_CREATED && edit.sourceId) {
                navigation.ExpandSource(*edit.sourceId);
            }
        }
        else {
            this->Report(result);
        }
        /* reads that completed while editing were suppressed. */
        this->pendingRefresh.playlists = true;
    };
}

LRESULT MainWindow::OnPlaylistCommand(WORD, WORD command, HWND, BOOL&) {
    return PlaylistCommand(command, navigation.selectedPlaylist, navigation.sidebar.GetCurSel());
}

LRESULT MainWindow::PlaylistCommand(WORD command, int64_t target, int row) {
    if (!library || !navigation.writable) {
        return 0;
    }

    try {
        const auto ticket = collectionTicket;

        if (command == IDM_CREATE_PLAYLIST) {
            BeginPlaylistEdit(-1, 0, navigation.SelectedSource());
        }
        else if (command == IDM_CREATE_SMART_PLAYLIST) {
            EditSmartPlaylist(0, navigation.SelectedSource());
        }
        else if (target) {
            if (command == IDM_RENAME_PLAYLIST) {
                BeginPlaylistEdit(row, target, {});
            }
            else if (command == IDM_EDIT_SMART_PLAYLIST) {
                EditSmartPlaylist(target, {});
            }
            else if (command == IDM_COPY_PLAYLIST) {
                CopyPlaylist(target);
            }
            else if (command == IDM_DELETE_PLAYLIST &&
                MessageBox(Localize(L"delete_this_playlist").c_str(), L"musikcube", MB_YESNO | MB_DEFBUTTON2) ==
                    IDYES &&
                ticket == collectionTicket && library)
            {
                library->DeletePlaylist(
                    *session.musikcore, target, PlaylistEditCompletion(MC_PLAYLIST_DELETED, { target, {}, {} }));
            }
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }

    return 0;
}

void MainWindow::PositionPlaylistEditor() {
    if (!navigation.playlistEditor || navigation.playlistEditRow < 0) {
        return;
    }

    RECT bounds {};

    if (navigation.sidebar.GetItemRect(navigation.playlistEditRow, &bounds) == LB_ERR) {
        return;
    }

    bounds = InlineEditBounds(navigation.playlistEditRow, bounds);
    InflateRect(&bounds, 0, -frameLayout.Pixels(navigation.sidebar, 2));


    RECT current {};
    ::GetWindowRect(navigation.playlistEditor, &current);
    ::MapWindowPoints(nullptr, navigation.sidebar, reinterpret_cast<POINT*>(&current), 2);
    POINT textPosition {};

    if (::SendMessageW(navigation.playlistEditor, EM_POSFROMCHAR, reinterpret_cast<WPARAM>(&textPosition), 0) != -1) {
        bounds.left -= textPosition.x;
    }

    if (!EqualRect(&bounds, &current)) {
        ::SetWindowPos(navigation.playlistEditor, nullptr, bounds.left, bounds.top, bounds.right - bounds.left,
            bounds.bottom - bounds.top, SWP_NOZORDER | SWP_NOACTIVATE);
        wtl::AlignInlineEdit(navigation.playlistEditor, bounds);
    }
}

LRESULT CALLBACK MainWindow::PlaylistEditInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    auto& self = *reinterpret_cast<MainWindow*>(data);

    if (wtl::HandleInlineWordDelete(hwnd, message, w)) {
        return 0;
    }

    if (message == WM_KEYDOWN && (w == VK_RETURN || w == VK_ESCAPE)) {
        self.FinishPlaylistEdit(w == VK_RETURN);
        return 0;
    }

    if (message == WM_KILLFOCUS) {
        self.FinishPlaylistEdit(false);
        return 0;
    }

    return DefSubclassProc(hwnd, message, w, l);
}

void MainWindow::BeginPlaylistEdit(int row, int64_t target, std::optional<int32_t> source) {
    if (!library) {
        return;
    }

    const bool combined = row > navigation.globalPlaylistRow;
    if (navigation.playlistEditor) {
        FinishPlaylistEdit(false);
    }

    std::wstring text;
    if (target) {
        row = navigation.PlaylistRow(target, combined);
        const auto* entry = navigation.FindPlaylist(target);
        if (row < 0 || !entry) {
            return;
        }
        text = wtl::Wide(entry->name);
    }
    else {
        text = L"New Playlist";
        row = source ? navigation.SourceRow(*source) : navigation.globalPlaylistRow;
        if (row < 0) {
            return;
        }

        ++row;
        navigation.sidebar.InsertString(row, L"");
        SidebarRow draft;
        draft.nested = source.has_value();
        navigation.sidebarRows.insert(navigation.sidebarRows.begin() + row, draft);

        if (row <= navigation.globalPlaylistRow) {
            ++navigation.globalPlaylistRow;
        }
    }

    RECT bounds {};

    if (navigation.sidebar.GetItemRect(row, &bounds) == LB_ERR) {
        return;
    }

    RECT client {};
    navigation.sidebar.GetClientRect(&client);

    if (bounds.top < 0 || bounds.bottom > client.bottom) {
        navigation.sidebar.SetTopIndex(row);
    }

    PositionSearch();
    navigation.sidebar.GetItemRect(row, &bounds);
    bounds = InlineEditBounds(row, bounds);
    InflateRect(&bounds, 0, -frameLayout.Pixels(navigation.sidebar, 2));


    navigation.playlistEditRow = row;
    navigation.playlistEditTarget = target;
    navigation.playlistEditSource = source;
    navigation.playlistEditor = CreateWindowExW(0, L"EDIT", text.c_str(), WS_CHILD | ES_MULTILINE | ES_AUTOHSCROLL,
        bounds.left, bounds.top, std::max(0L, bounds.right - bounds.left), std::max(0L, bounds.bottom - bounds.top),
        navigation.sidebar, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!navigation.playlistEditor) {
        FinishPlaylistEdit(false);
        return;
    }

    RECT rowBounds {};

    if (navigation.sidebar.GetItemRect(row, &rowBounds) != LB_ERR) {
        ::InvalidateRect(navigation.sidebar, &rowBounds, FALSE);
    }

    wtl::Theme::ApplyNativeControl(navigation.playlistEditor);
    HFONT editFont = FontFor(navigation.sidebar, row == navigation.sidebar.GetCurSel());
    ::SendMessageW(navigation.playlistEditor, WM_SETFONT, (WPARAM) editFont, TRUE);
    wtl::AlignInlineEdit(navigation.playlistEditor, bounds);
    PositionPlaylistEditor();
    SetWindowSubclass(navigation.playlistEditor, PlaylistEditInput, 1, reinterpret_cast<DWORD_PTR>(this));
    wtl::Frame::Opaque(navigation.playlistEditor);
    ::ShowWindow(navigation.playlistEditor, SW_SHOWNA);
    ::SetFocus(navigation.playlistEditor);
    ::SendMessageW(navigation.playlistEditor, EM_SETSEL, 0, -1);
}

void MainWindow::FinishPlaylistEdit(bool accept) {
    HWND editor = navigation.playlistEditor;
    navigation.playlistEditor = nullptr;
    int row = navigation.playlistEditRow;
    auto target = navigation.playlistEditTarget;
    auto source = navigation.playlistEditSource;
    navigation.playlistEditRow = -1;
    std::wstring name;

    if (editor) {
        int length = ::GetWindowTextLengthW(editor);
        name.resize(length + 1);
        ::GetWindowTextW(editor, name.data(), length + 1);
        name.resize(length);
        ::DestroyWindow(editor);
    }

    if (!target && row >= 0 && row < navigation.sidebar.GetCount()) {
        navigation.sidebar.DeleteString(row);
        navigation.sidebarRows.erase(navigation.sidebarRows.begin() + row);
    }

    RebuildSidebar();

    if (this->closing || !this->library || !this->session.musikcore) {
        return;
    }
    if (!accept || name.empty()) {
        this->RefreshPlaylists();
        return;
    }

    try {
        auto utf8 = wtl::Utf8(name);

        if (target) {
            library->RenamePlaylist(
                *session.musikcore, target, utf8, PlaylistEditCompletion(MC_PLAYLIST_RENAMED, { target, utf8, {} }));
        }
        else {
            mc_playlist_create_options options = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
            options.name = utf8.c_str();

            if (source) {
                options.ownership = MC_PLAYLIST_SOURCE;
                options.source_id = *source;
            }

            // CreatePlaylist accepts a C callback, unlike rename and delete.
            auto state = std::make_unique<api::PlaylistWriteCompletion>(
                PlaylistEditCompletion(MC_PLAYLIST_CREATED, { 0, utf8, source }));
            library->CreatePlaylist(
                *session.musikcore, options, {},
                [](mc_result result, int64_t id, const mc_error*, void* user) {
                    std::unique_ptr<api::PlaylistWriteCompletion> complete(
                        static_cast<api::PlaylistWriteCompletion*>(user));
                    (*complete)(result, id, {});
                },
                state.get());
            state.release();
        }
    }
    catch (const api::Error& error) {
        this->Report(error.Result());
        this->RefreshPlaylists();
    }
}
