#include "app/main-window.h"
#include "app/dialogs/dialogs.h"
#include "shared/theme/menu.h"
#include <algorithm>

std::wstring MainWindow::ScanActivity(LibraryId id) const {
    if (const auto count = this->connections->ScanUpdates(id)) {
        return Localize(L"indexing_tracks") + L" " + std::to_wstring(*count);
    }
    return {};
}

void MainWindow::OnScan(LibraryId id, const mc_indexer_event& event) {
    if (this->closing) {
        return;
    }

    const auto tab = std::find(this->libraryTabs.begin(), this->libraryTabs.end(), id);
    if (tab != this->libraryTabs.end()) {
        this->tabs.SetActivity(tab - this->libraryTabs.begin(), this->ScanActivity(id));
    }
    if (event.type == MC_INDEXER_STARTED) {
        return;
    }
    if (event.type == MC_INDEXER_FAILED) {
        this->Report(event.payload.result);
    }
    if (!this->library || id != this->connections->Active()) {
        return;
    }

    if (event.type == MC_INDEXER_PROGRESS) {
        /* a batch is already committed. let the current read finish before
        submitting another and leave specific selections alone. */
        const auto& changes = this->categorySelectionChanges;
        const bool selecting = std::any_of(changes.begin(), changes.end(), [](const auto& row) {
            return row.has_value();
        });
        if (selecting || this->categories.Busy() || !this->ShowingAllTracks()) {
            return;
        }

        /* a selected track pins its row, but does not filter the categories. */
        this->RefreshCategories();
        if (!this->trackList.control.GetSelectedCount()) {
            this->Refresh(0, TrackRefresh::ScanProgress);
        }
        return;
    }

    /* even a cancelled or failed scan can commit earlier batches. */
    this->previousAllTracks.reset();
    this->RefreshCategories();
    if (this->navigation.selectedPlaylist) {
        this->OpenSelectedPlaylist();
    }
    else {
        this->Refresh();
    }
}

void MainWindow::SyncLibraryTabs() {
    std::vector<wtl::TabStrip::Item> items;
    const auto& order = connections->Settings().order;

    // Explicit close, uncheck and deletion all retire a tab. A network
    // failure keeps it in the order so reconnect can restore its position.
    for (auto id : libraryTabs) {
        if (std::find(order.begin(), order.end(), id) == order.end()) {
            savedViews.erase(id);
            navigation.ForgetSource(id);
        }
    }

    const bool resize = libraryTabs.size() != order.size();
    libraryTabs = order;

    int selected = 0;
    for (const auto id : order) {
        if (id == connections->Active()) {
            selected = static_cast<int>(items.size());
        }

        if (id == DefaultLocalLibrary) {
            items.push_back({ Localize(L"local"), L"computer", order.size() > 1, false, this->ScanActivity(id), id });
            continue;
        }

        const auto& saved = this->connections->Settings();
        const auto* profile = FindServer(saved.remotes, id);
        if (!profile) {
            for (const auto& local : saved.locals) {
                if (local.id == id) {
                    items.push_back({ wtl::Wide(local.name), L"computer", true, false, this->ScanActivity(id), id });
                    break;
                }
            }
            continue;
        }
        const auto* icon = profile->controlPlayback ? L"network-server" : L"network-live";
        wtl::TabStrip::Item item { wtl::Wide(profile->Title()), icon, true };
        const bool connecting = connections->IsConnecting(id);
        item.muted = !connections->IsOpen(id);
        if (!item.muted) {
            connectionErrors.erase(id);
        }

        if (id == connections->Active() && (connecting || item.muted)) {
            const auto error = connectionErrors.find(id);
            auto title = Localize(connecting ? L"server_connecting" : L"server_disconnected");
            constexpr wchar_t NameToken[] = L"{name}";
            const auto placeholder = title.find(NameToken);
            if (placeholder != std::wstring::npos) {
                title.replace(placeholder, std::size(NameToken) - 1, item.text);
            }

            connectionMessage.connecting = connecting;
            connectionMessage.title = title;
            connectionMessage.detail = !connecting && error != connectionErrors.end() ? error->second : L"";
            const auto text = title + (connectionMessage.detail.empty() ? L"" : L"\n" + connectionMessage.detail);
            status.SetWindowText(text.c_str());
            status.Invalidate(FALSE);
            reconnect.EnableWindow(!connecting);
            this->editConnection.EnableWindow(!connecting);
        }
        items.push_back(std::move(item));
    }

    tabs.SetItems(std::move(items), selected);
    const bool resizedTabs = this->tabs.FitItems();
    if (!this->connections->Ready()) {
        /* an offline tab has no library refresh to update the transport. */
        this->UpdatePlayback();
        this->ReadCover();
    }
    if (navigation.showQueue && trackList.control.IsWindow()) {
        trackList.control.Invalidate(FALSE);
    }

    // A background tab can open or close without changing the active library.
    if (resize || resizedTabs) {
        wtl::ChildLayout layout(m_hWnd);
        ArrangeToolbar(layout);
        layout.Apply();
    }
}

void MainWindow::SelectLibraryTab(int index) {
    if (index < 0 || static_cast<size_t>(index) >= libraryTabs.size()) {
        return;
    }

    try {
        connections->Select(libraryTabs[index]);
    }
    catch (const std::exception& error) {
        SyncLibraryTabs();
        ConnectionError(DefaultLocalLibrary, wtl::Wide(error.what()));
    }
}

void MainWindow::MoveLibraryTab(int from, int to) {
    if (from < 0 || to < 0 || static_cast<size_t>(std::max(from, to)) >= libraryTabs.size()) {
        return;
    }

    try {
        connections->Move(libraryTabs[from], libraryTabs[to]);
    }
    catch (const std::exception& error) {
        ConnectionError(DefaultLocalLibrary, wtl::Wide(error.what()));
    }
}

LRESULT MainWindow::OnLibraryChoice(int, LPNMHDR, BOOL&) {
    SelectLibraryTab(libraryChoice.GetCurSel());
    return 0;
}

void MainWindow::RestoreLibrarySelection(const std::wstring& remoteHost) {
    try {
        connections->Restore(remoteHost);
    }
    catch (const std::exception& error) {
        ConnectionError(DefaultLocalLibrary, wtl::Wide(error.what()));
    }
}

void MainWindow::ConnectionError(LibraryId id, const std::wstring& message) {
    const auto* profile = FindServer(connections->Settings().remotes, id);
    session.activityLog.Append(profile ? wtl::Wide(profile->Title()) + L": " + message : message);
    // Connection callbacks may arrive after another tab was selected. Never
    // open a modal window or replace a different server's status from here.
    if (profile) {
        connectionErrors[id] = message;
        SyncLibraryTabs();
        if (id == connections->Active()) {
            LayoutBrowse();
        }
        return;
    }

    status.SetWindowText(message.c_str());
}

void MainWindow::ShowAddLibraryMenu() {
    enum Action { NewLocal = 1, NewRemote };
    CMenu menu;
    menu.CreatePopupMenu();
    menu.AppendMenu(MF_STRING, NewLocal, Localize(L"new_local_library").c_str());
    menu.AppendMenu(MF_STRING, NewRemote, Localize(L"new_remote_library").c_str());

    RECT bounds {};
    this->connectionsButton.GetWindowRect(&bounds);
    const bool above = this->frameLayout.tabsBottom;
    const UINT flags = TPM_RETURNCMD | TPM_LEFTALIGN | (above ? TPM_BOTTOMALIGN : TPM_TOPALIGN);
    const auto action =
        wtl::Theme::TrackMenu(menu, flags, bounds.left, above ? bounds.top : bounds.bottom, this->m_hWnd);
    if (action == NewLocal) {
        this->ShowLocalLibraries(std::nullopt);
    }
    else if (action == NewRemote) {
        this->ShowConnections(std::nullopt);
    }
}

void MainWindow::ShowLocalLibraries(std::optional<LibraryId> selected) {
    if (this->editingConnections || this->closing) {
        return;
    }
    this->editingConnections = true;
    EditLocalLibraries(this->m_hWnd, *this->connections, selected);
    this->editingConnections = false;
}

void MainWindow::ShowConnections(std::optional<LibraryId> selected) {
    if (editingConnections || closing) {
        return;
    }

    editingConnections = true;
    auto draft = EditConnections(m_hWnd, connections->Settings(), selected);
    editingConnections = false;
    if (!draft) {
        return;
    }

    try {
        std::vector<LibraryId> changedServers;
        for (const auto& profile : draft->remotes) {
            const auto* prior = FindServer(connections->Settings().remotes, profile.id);
            if (prior && !prior->SameEndpoint(profile)) {
                changedServers.push_back(profile.id);
            }
        }

        connections->Apply(std::move(*draft));

        // Apply can save the outgoing view while detaching the old session.
        // Never send that library's search or selection IDs to a new host.
        for (auto id : changedServers) {
            savedViews.erase(id);
            navigation.ForgetSource(id);
        }

        for (auto it = connectionErrors.begin(); it != connectionErrors.end();) {
            if (!this->connections->Settings().IsOpen(it->first)) {
                it = connectionErrors.erase(it);
            }
            else {
                ++it;
            }
        }
    }
    catch (const std::exception& failure) {
        ConnectionError(DefaultLocalLibrary, wtl::Wide(failure.what()));
    }
}

LRESULT MainWindow::OnCollection(WORD, WORD command, HWND, BOOL&) {
    if (command == IDC_CONNECTIONS) {
        this->ShowAddLibraryMenu();
    }
    else if (command == IDM_LOCAL_LIBRARY) {
        try {
            this->connections->Select(DefaultLocalLibrary);
        }
        catch (const std::exception& error) {
            this->ConnectionError(DefaultLocalLibrary, wtl::Wide(error.what()));
        }
    }
    else if (command == IDC_RECONNECT) {
        if (!connections->Ready() && !connections->IsConnecting(connections->Active())) {
            libraryChoice.SetFocus();
            connections->Reconnect(connections->Active());
        }
    }
    else if (command == IDM_CLOSE_CONNECTION) {
        PostMessage(CloseLibraryTab, connections->Active());
    }
    else {
        auto selected = connections->Active();
        if (this->connections->ActiveIsLocal()) {
            for (auto id : libraryTabs) {
                if (connectionErrors.count(id)) {
                    selected = id;
                    break;
                }
            }
        }
        ShowConnections(selected);
    }

    return 0;
}

void MainWindow::ShowLibraryTabMenu(LibraryId id) {
    const auto* profile = FindServer(connections->Settings().remotes, id);
    enum TabAction { Disconnect = 1, Reconnect, TogglePlayback, Edit, CloseTab };
    POINT point {};
    GetCursorPos(&point);
    HMENU menu = CreatePopupMenu();
    if (profile) {
        if (this->connections->IsOpen(id)) {
            AppendMenuW(menu, MF_STRING, Disconnect, Localize(L"disconnect_action").c_str());
        }
        else {
            AppendMenuW(menu, MF_STRING, Reconnect, Localize(L"reconnect").c_str());
        }
        const auto* action = profile->controlPlayback ? L"stream_to_computer" : L"control_playback_on_server";
        AppendMenuW(menu, MF_STRING, TogglePlayback, Localize(action).c_str());
        AppendMenuW(menu, MF_STRING, Edit, Localize(L"edit_connection").c_str());
    }
    else {
        AppendMenuW(menu, MF_STRING, Edit, Localize(L"edit_library").c_str());
        if (id != DefaultLocalLibrary || this->libraryTabs.size() > 1) {
            AppendMenuW(menu, MF_STRING, CloseTab, Localize(L"close_tab_action").c_str());
        }
    }
    const auto command = wtl::Theme::TrackMenu(menu, TPM_RETURNCMD, point.x, point.y, this->m_hWnd);
    DestroyMenu(menu);

    try {
        if (command == Disconnect) {
            connections->Disconnect(id);
        }
        else if (command == Reconnect) {
            connections->Reconnect(id);
        }
        else if (command == TogglePlayback) {
            connections->ToggleServerPlayback(id);
        }
        else if (command == CloseTab) {
            this->PostMessage(CloseLibraryTab, id);
        }
        else if (command == Edit && this->connections->Settings().IsLocal(id)) {
            this->ShowLocalLibraries(id);
        }
        else if (command == Edit) {
            this->ShowConnections(id);
        }
    }
    catch (const std::exception& error) {
        ConnectionError(id, wtl::Wide(error.what()));
    }
}

LRESULT MainWindow::OnCloseLibraryTab(UINT, WPARAM value, LPARAM, BOOL&) {
    const auto id = static_cast<LibraryId>(value);
    const auto* profile = FindServer(connections->Settings().remotes, id);
    const auto& settings = this->connections->Settings();
    if (!settings.IsOpen(id) || (id == DefaultLocalLibrary && settings.order.size() == 1)) {
        return 0;
    }

    const auto title = Localize(profile ? L"remote_libraries" : L"local_libraries");
    auto name = profile ? wtl::Wide(profile->Title()) : Localize(L"local");
    for (const auto& local : settings.locals) {
        if (local.id == id) {
            name = wtl::Wide(local.name);
            break;
        }
    }
    const auto prompt = Localize(L"close_connection") + L" \u201c" + name + L"\u201d?";
    const auto closeTab = Localize(L"close_tab_action");
    const auto detail = Localize(profile ? L"close_tab_detail" : L"close_local_detail");
    const TASKDIALOG_BUTTON button { IDYES, closeTab.c_str() };
    TASKDIALOGCONFIG dialog { sizeof(dialog) };
    dialog.hwndParent = m_hWnd;
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    dialog.pszWindowTitle = title.c_str();
    dialog.pszMainInstruction = prompt.c_str();
    dialog.pszContent = detail.c_str();
    dialog.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    dialog.nDefaultButton = IDCANCEL;
    dialog.cButtons = 1;
    dialog.pButtons = &button;
    int choice = IDCANCEL;
    if (FAILED(TaskDialogIndirect(&dialog, &choice, nullptr, nullptr)) || choice != IDYES) {
        return 0;
    }

    try {
        connections->Close(id);
        connectionErrors.erase(id);
    }
    catch (const std::exception& error) {
        ConnectionError(DefaultLocalLibrary, wtl::Wide(error.what()));
    }

    return 0;
}
