#include "app/main-window.h"
#include "shared/theme/menu.h"

void MainWindow::SizeLibraryTabs() {
    constexpr int SingleWidth = 88;
    constexpr int TabWidth = 130;
    constexpr int TabHeight = 27;
    TabCtrl_SetItemSize(libraryChoice, Scale(libraryTabs.size() == 1 ? SingleWidth : TabWidth), Scale(TabHeight));
}

void MainWindow::SyncLibraryTabs() {
    std::vector<wtl::TabStrip::Item> items;
    const auto& order = connections->TabOrder();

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
    if (resize) {
        SizeLibraryTabs();
    }

    int selected = 0;
    for (const auto id : order) {
        if (id == connections->Active()) {
            selected = static_cast<int>(items.size());
        }

        if (id == LocalLibrary) {
            items.push_back({ Localize(L"local"), L"computer" });
            continue;
        }

        const auto* profile = FindServer(connections->Profiles(), id);
        const auto* icon = profile->controlPlaybackOnServer ? L"network-server" : L"network-live";
        wtl::TabStrip::Item item { profile->Title(), icon, true };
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
        }
        items.push_back(std::move(item));
    }

    tabs.SetItems(std::move(items), selected);
    if (!this->connections->Ready()) {
        /* an offline tab has no library refresh to update the transport. */
        this->UpdatePlayback();
        this->ReadCover();
    }
    if (navigation.showQueue && trackList.control.IsWindow()) {
        trackList.control.Invalidate(FALSE);
    }

    // A background tab can open or close without changing the active library.
    if (resize) {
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
        ConnectionError(LocalLibrary, wtl::Wide(error.what()));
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
        ConnectionError(LocalLibrary, wtl::Wide(error.what()));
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
        ConnectionError(LocalLibrary, wtl::Wide(error.what()));
    }
}

void MainWindow::ConnectionError(ServerId id, const std::wstring& message) {
    const auto* profile = FindServer(connections->Profiles(), id);
    session.activityLog.Append(profile ? profile->Title() + L": " + message : message);
    // Connection callbacks may arrive after another tab was selected. Never
    // open a modal window or replace a different server's status from here.
    if (id != LocalLibrary) {
        connectionErrors[id] = message;
        SyncLibraryTabs();
        if (id == connections->Active()) {
            LayoutBrowse();
        }
        return;
    }

    status.SetWindowText(message.c_str());
}

void MainWindow::ShowConnections(ServerId selected) {
    if (editingConnections || closing) {
        return;
    }

    editingConnections = true;
    auto draft = EditConnections(m_hWnd, connections->Profiles(), selected);
    editingConnections = false;
    if (!draft) {
        return;
    }

    try {
        std::vector<ServerId> changedServers;
        for (const auto& profile : *draft) {
            const auto* prior = FindServer(connections->Profiles(), profile.id);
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
            const auto* profile = FindServer(connections->Profiles(), it->first);
            if (!profile || !profile->open) {
                it = connectionErrors.erase(it);
            }
            else {
                ++it;
            }
        }
    }
    catch (const std::exception& failure) {
        ConnectionError(LocalLibrary, wtl::Wide(failure.what()));
    }
}

LRESULT MainWindow::OnCollection(WORD, WORD command, HWND, BOOL&) {
    if (command == IDM_LOCAL_LIBRARY) {
        const auto local = std::find(libraryTabs.begin(), libraryTabs.end(), LocalLibrary);
        SelectLibraryTab(static_cast<int>(local - libraryTabs.begin()));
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
        if (selected == LocalLibrary) {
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

void MainWindow::ShowLibraryTabMenu(ServerId id) {
    const auto* profile = FindServer(connections->Profiles(), id);
    if (!profile) {
        return;
    }
    enum { Disconnect = 1, Reconnect, TogglePlayback, Edit };
    POINT point {};
    GetCursorPos(&point);
    HMENU menu = CreatePopupMenu();
    if (connections->IsOpen(id)) {
        AppendMenuW(menu, MF_STRING, Disconnect, Localize(L"disconnect_action").c_str());
    }
    else {
        AppendMenuW(menu, MF_STRING, Reconnect, Localize(L"reconnect").c_str());
    }
    const auto* action = profile->controlPlaybackOnServer ? L"stream_to_computer" : L"control_playback_on_server";
    AppendMenuW(menu, MF_STRING, TogglePlayback, Localize(action).c_str());
    AppendMenuW(menu, MF_STRING, Edit, Localize(L"edit_connection").c_str());
    const auto command = wtl::Theme::TrackMenu(menu, TPM_RETURNCMD, point.x, point.y, m_hWnd);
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
        else if (command == Edit) {
            ShowConnections(id);
        }
    }
    catch (const std::exception& error) {
        ConnectionError(id, wtl::Wide(error.what()));
    }
}

LRESULT MainWindow::OnCloseLibraryTab(UINT, WPARAM value, LPARAM, BOOL&) {
    const auto id = static_cast<ServerId>(value);
    const auto* profile = FindServer(connections->Profiles(), id);
    if (!profile || !profile->open) {
        return 0;
    }

    const auto title = Localize(L"connections");
    const auto prompt = Localize(L"close_connection") + L" \u201c" + profile->Title() + L"\u201d?";
    const auto closeTab = Localize(L"close_tab_action");
    const auto detail = Localize(L"close_tab_detail");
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
        ConnectionError(LocalLibrary, wtl::Wide(error.what()));
    }

    return 0;
}
