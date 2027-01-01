#include "main-window.h"
#include "app/dialogs/dialogs.h"
#include "entry-points.h"
#include "app/player-instance.h"
#include "shared/drawing/panel.h"
#include "shared/controls/sidebar.h"
#include "shared/theme/caption-theme.h"
#include "shared/layout/window-placement.h"

void MainWindow::ApplyCaptionTheme() {
    wtl::ApplyCaptionTheme(m_hWnd);
}

LRESULT MainWindow::OnCreate(UINT, WPARAM, LPARAM, BOOL&) {
    const auto paintBackground = [this](HDC dc, RECT) {
        if (this->connections && !this->connections->Ready() && !wtl::Theme::IsDark()) {
            /* match the opaque corners of the native connection buttons. */
            const RECT body = this->frameLayout.LibraryBounds(this->m_hWnd);
            wtl::PaintOpaque(this->m_hWnd, dc, body, [&](HDC buffer) {
                ::FillRect(buffer, &body, GetSysColorBrush(COLOR_3DFACE));
            });
        }
        const RECT bounds = frameLayout.TabBar(m_hWnd).Bounds(!frameLayout.tabsBottom);
        wtl::PaintPanel(m_hWnd, dc, bounds, [&](HDC buffer) {
            tabs.PaintBackground(buffer, bounds);
        });
    };
    if (!frame.Attach(m_hWnd, paintBackground)) {
        return -1;
    }

    /* the thumbnail belongs to the frame for its entire lifetime. the
    toolbar buttons must wait until Explorer creates a taskbar entry. */
    const BOOL enabled = TRUE;
    DwmSetWindowAttribute(this->m_hWnd, DWMWA_HAS_ICONIC_BITMAP, &enabled, sizeof(enabled));
    DwmSetWindowAttribute(this->m_hWnd, DWMWA_FORCE_ICONIC_REPRESENTATION, &enabled, sizeof(enabled));

    ApplyCaptionTheme();
    frameLayout.LoadDocking();

    if (!sourcePane.Create(m_hWnd)) {
        return -1;
    }

    navigation.sidebar.Create(sourcePane.Window(), CWindow::rcDefault, nullptr,
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | WS_CLIPCHILDREN | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT |
            LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
        0, Sidebar);
    SetWindowSubclass(navigation.sidebar, SidebarInput, 1, (DWORD_PTR) this);
    wtl::AttachSidebar(navigation.sidebar);
    this->navigation.sidebarTips = ::CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        this->navigation.sidebar, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (this->navigation.sidebarTips) {
        TOOLINFOW tool { sizeof(tool) };
        tool.hwnd = this->navigation.sidebar;
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.uId = reinterpret_cast<UINT_PTR>(tool.hwnd);
        tool.lpszText = LPSTR_TEXTCALLBACKW;
        ::SendMessageW(this->navigation.sidebarTips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }

    CreateToolbar();
    CreateLibraryControls();
    wtl::Frame::Opaque(reconnect);
    wtl::Frame::Opaque(this->editConnection);
    wtl::Frame::Opaque(navigation.search);
    CreatePlayerControls();
    this->frame.CacheWindowResize(
        [this]() {
            this->Relayout();
        },
        { this->categories.genreHeading, this->categories.artistHeading, this->categories.albumHeading,
            this->equalizerHeading, this->status, this->transport.nowPlaying, this->transport.credits,
            this->transport.position, this->transport.elapsed, this->transport.durationLabel });
    this->splitters.SetStyle(wtl::Splitter::Style::Plain);
    if (!this->splitters.Create(
            m_hWnd, nullptr,
            [this] {
                ArrangeChildren();
            },
            [this] {
                SaveDocking();
            }))
    {
        return -1;
    }
    this->mini.Initialize(this->m_hWnd, this->transport, [this]() {
        this->SyncMeters();
    });
    this->cover.imageChanged = [this](CImage* image) {
        this->mini.SetCover(image);
        DwmInvalidateIconicBitmaps(this->m_hWnd);
    };
    cover.revealChanged = [this] {
        Relayout();
    };

    for (HWND child = ::GetWindow(m_hWnd, GW_CHILD); child; child = ::GetWindow(child, GW_HWNDNEXT)) {
        CWindow(child).ModifyStyle(0, WS_CLIPSIBLINGS);
    }

    transport.toolIcons.Attach(m_hWnd,
        { settingsButton, eqButton, visualsButton, transport.shuffle, transport.repeat, transport.mute,
            transport.previous, transport.playPause, transport.stop, transport.next, connectionsButton });
    SetFonts();
    ApplyTheme();

    try {
        session.Open(m_hWnd, Wake);
        connections = std::make_unique<Connections>(
            *session.musikcore, *session.playback,
            [this] {
                SyncLibraryTabs();
            },
            [this] {
                LoadCollection();
            },
            [this](LibraryId id, const std::wstring& error) {
                ConnectionError(id, error);
            });

        ListenForUpdates();

        LoadCollection();
        this->tray.Initialize(this->m_hWnd);

        if (frameLayout.tree.Contains(DockItem::Equalizer)) {
            equalizer = CreateDockedEqualizer(*session.musikcore, m_hWnd);

            wtl::Frame::Opaque(equalizer);
            if (!equalizer) {
                frameLayout.tree.Remove(DockItem::Equalizer);
            }
        }
    }
    catch (const std::exception& error) {
        MessageBoxA(m_hWnd, error.what(), "musikcore startup failed", MB_OK | MB_ICONERROR);

        return -1;
    }

    return 0;
}

void MainWindow::ListenForUpdates() {
    session.playbackListener = session.playback->RegisterListener([this](const mc_playback_event& notification) {
        this->UpdatePlayback();

        if (notification.type == MC_PLAYBACK_CHANGED_TRACK || notification.type == MC_PLAYBACK_CHANGED_TARGET) {
            this->ReadCover();
        }
    });

    session.queueListener = session.playback->RegisterQueueListener([this](const mc_play_queue_event&) {
        if (queueRemoval.Pending()) {
            try {
                Report(queueRemoval.Continue(*session.playback));
            }
            catch (const api::Error& error) {
                queueRemoval = {};
                Report(error.Result());
            }
        }
        if (navigation.showQueue) {
            this->RefreshQueue();
        }
    });

    session.playlistListener = session.musikcore->RegisterPlaylistListener([this](const mc_playlist_event& event) {
        if (this->closing || event.type > MC_PLAYLIST_DELETED) {
            return;
        }
        // A scoped local refresh won't include deletions in other open sources.
        if (event.type == MC_PLAYLIST_DELETED && this->connections->ActiveIsLocal()) {
            Navigation::ApplyPlaylistEdit(navigation.playlists, event.type, { event.payload.playlist_id, {}, {} });
        }
        this->RefreshPlaylists();
        if (event.type == MC_PLAYLIST_CONTENTS_CHANGED && this->library && this->navigation.selectedPlaylist &&
            this->navigation.selectedPlaylist == event.payload.playlist_id)
        {
            this->OpenSelectedPlaylist();
        }
    });
}

void MainWindow::ListenForScans() {
    this->session.indexerListener = this->library->RegisterIndexerListener(
        *this->session.musikcore, [this](const mc_indexer_event& event) {
            if (this->closing || !this->library || event.type > MC_INDEXER_FAILED) {
                return;
            }

            if (event.type == MC_INDEXER_FAILED) {
                this->Report(event.payload.result);
            }
            else {
                auto text = L"Indexing: " + std::to_wstring(event.payload.updates) + L" tracks processed";
                this->status.SetWindowText(text.c_str());
            }
            if (event.type == MC_INDEXER_STARTED || event.type == MC_INDEXER_PROGRESS) {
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
        });
}

LRESULT MainWindow::OnMinimum(UINT, WPARAM, LPARAM l, BOOL&) {
    auto* size = reinterpret_cast<MINMAXINFO*>(l);
    constexpr SIZE minimumFrame { 710, 405 };
    size->ptMinTrackSize = { Scale(minimumFrame.cx), Scale(minimumFrame.cy) };
    return 0;
}

void MainWindow::SyncMeters(bool showing) {
    if (!this->closing && this->session.musikcore) {
        if (!showing || !this->transport.isPlaying) {
            this->thumbnail = Thumbnail::Idle;
        }
        this->transport.SyncMeters(*this->session.musikcore, this->m_hWnd,
            showing && !this->IsIconic() && this->status.IsWindowVisible(), this->mini.Visible(),
            this->thumbnail != Thumbnail::Idle);
    }
}

LRESULT MainWindow::OnVisibility(UINT, WPARAM shown, LPARAM, BOOL& handled) {
    this->SyncMeters(shown != 0);
    handled = FALSE;
    return 0;
}

LRESULT MainWindow::OnEndSession(UINT, WPARAM ending, LPARAM, BOOL& handled) {
    if (ending) {
        this->DestroyWindow();
    }
    handled = FALSE;
    return 0;
}

void MainWindow::RestorePlayer() {
    this->mini.Dismiss(true);
    this->tray.Restore();
    this->SyncMeters();
}

LRESULT MainWindow::OnTray(WORD event, WORD id, HWND, BOOL&) {
    if (!this->IsWindowEnabled() && (id == IDM_TRAY_TOGGLE || id == IDM_TRAY_RESTORE)) {
        ::SetForegroundWindow(::GetLastActivePopup(this->m_hWnd));
        return 0;
    }

    if (id == IDM_TRAY_TOGGLE && this->tray.CloseToTray()) {
        this->mini.Toggle(this->tray.Bounds(), event == NIN_KEYSELECT, this->frame.AcrylicActive());
    }
    else if (id == IDM_TRAY_RESTORE) {
        this->RestorePlayer();
        if (!this->tray.CloseToTray()) {
            this->session.activityLog.Append(Localize(L"tray_unavailable"));
        }
    }
    else {
        this->mini.Dismiss(true);

        if (id == IDM_EXIT) {
            this->ShowWindow(SW_HIDE);
            this->DestroyWindow();
        }
        else if (id == IDM_TRAY_REFRESH) {
            this->tray.RefreshIcon();
        }
    }
    return 0;
}

LRESULT MainWindow::OnClose(UINT, WPARAM, LPARAM, BOOL&) {
    if (this->tray.CloseToTray()) {
        this->mini.Dismiss();
        this->tray.Hide();
    }
    else {
        this->SendMessage(WM_COMMAND, IDM_EXIT);
    }
    return 0;
}

LRESULT MainWindow::OnDestroy(UINT, WPARAM, LPARAM, BOOL&) {
    // Callbacks can still run while panes are being torn down. Make them
    // ignore late results before releasing controls and closing the session.
    closing = true;
    this->taskbar.Release();
    this->mini.Shutdown();
    this->tray.Remove();

    for (int i = 0; i < PaneIndex::Count; ++i) {
        if (dock.floating[i]) {
            DockFloating(i);
        }
    }

    KillTimer(CategoryRetryTimer);

    if (session.musikcore) {
        transport.StopTimers(*session.musikcore, m_hWnd);
    }

    cover.Clear();
    ++categories.categoryGeneration;
    ++trackList.generation;
    ResetSummary();
    previousAllTracks.reset();
    trackList.window.reset();
    queueRemoval = {};
    visibleQueue.reset();
    library.reset();
    if (connections) {
        connections->Shutdown();
    }

    session.Close();

    connectionMessage.ClearFonts();
    PlayerInstance::Remove(this->m_hWnd);
    PostQuitMessage(0);
    return 0;
}

LRESULT MainWindow::OnWake(UINT, WPARAM, LPARAM, BOOL&) {
    if (session.musikcore) {
        Report(session.musikcore->Dispatch());
    }

    return 0;
}

LRESULT MainWindow::OnTimer(UINT, WPARAM id, LPARAM, BOOL&) {
    switch (id) {
        case CategoryRetryTimer:
            KillTimer(CategoryRetryTimer);
            categories.RetryPages();
            break;

        case PlaybackPanel::ClockTimer:
            UpdatePlaybackClock();
            break;

        case PlaybackPanel::SpectrumTimer:
            transport.TickSpectrum(*session.musikcore, m_hWnd, status);
            this->mini.Update();

            /* only ask for another frame after Explorer has consumed the
            previous one. if it stops asking, release the preview's meter. */
            if (this->thumbnail == Thumbnail::Ready) {
                this->thumbnail = Thumbnail::Waiting;
                DwmInvalidateIconicBitmaps(this->m_hWnd);
            }
            else if (this->thumbnail == Thumbnail::Waiting) {
                this->thumbnail = Thumbnail::Idle;
                this->SyncMeters();
            }
            break;

        case SummaryRetryTimer:
            KillTimer(SummaryRetryTimer);
            ReadSummaryPage();
            break;

        case SearchTimer:
            if (searchRefreshPending) {
                ApplySearch();
            }
            break;
    }

    return 0;
}

void MainWindow::Report(mc_result result) {
    if (result != MC_OK) {
        session.activityLog.Append(L"musikcore error " + std::to_wstring(result));
    }
}

int RunMainWindow(PlayerInstance& player, int show, bool indexer, std::wstring remoteHost) {
    MainWindow window;

    if (!window.Create(nullptr, CWindow::rcDefault, L"musikcube", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN)) {
        return 1;
    }

    constexpr SIZE initialClient { 1000, 650 };
    wtl::SizeInitialWindow(window, initialClient);
    wtl::CenterWindowInWorkArea(window);

    window.Show(show);

    if (indexer) {
        window.PostMessage(WM_COMMAND, MainWindow::Folders);
    }

    window.RestoreLibrarySelection(remoteHost);
    if (!player.Publish(window)) {
        window.DestroyWindow();
        return 1;
    }

    constexpr int zoomStep = 10;
    constexpr LPARAM keyWasDown = 1L << 30;
    MSG message {};

    while (GetMessage(&message, nullptr, 0, 0) > 0) {
        if (window.TranslateMini(message)) {
            continue;
        }
        if (message.message == WM_KEYDOWN || message.message == WM_LBUTTONDOWN || message.message == WM_RBUTTONDOWN ||
            message.message == WM_MBUTTONDOWN || message.message == WM_MOUSEWHEEL)
        {
            window.CancelStartupReveal();
        }

        if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE && window.CancelDrag()) {
            continue;
        }

        /* let Windows traverse the visible tab stops, including the
        dividers. leave enter and escape to the focused control. */
        if (message.message == WM_KEYDOWN && message.wParam == VK_TAB && GetKeyState(VK_CONTROL) >= 0 &&
            GetAncestor(message.hwnd, GA_ROOT) == window.m_hWnd && IsDialogMessageW(window, &message))
        {
            continue;
        }

        if (message.message == WM_KEYDOWN && GetKeyState(VK_CONTROL) < 0) {
            if (message.wParam == 'K') {
                if (!(message.lParam & keyWasDown)) {
                    if (GetKeyState(VK_SHIFT) < 0) {
                        window.SendMessage(WM_COMMAND, IDM_REMOTE_LIBRARY);
                    }
                    else {
                        window.RevealPlayingTrack();
                    }
                }

                continue;
            }

            if (message.wParam == 'W' && !(message.lParam & keyWasDown)) {
                window.SendMessage(WM_COMMAND, IDM_CLOSE_CONNECTION);
                continue;
            }

            if (message.wParam == 'A' && window.SelectAll(message.hwnd)) {
                continue;
            }

            if (message.wParam == VK_ADD || message.wParam == VK_OEM_PLUS) {
                window.Zoom(zoomStep);
                continue;
            }

            if (message.wParam == VK_SUBTRACT || message.wParam == VK_OEM_MINUS) {
                window.Zoom(-zoomStep);
                continue;
            }

            if (message.wParam == '0' || message.wParam == VK_NUMPAD0) {
                window.Zoom(0);
                continue;
            }
        }

        if (message.message == WM_KEYDOWN && message.wParam == 'F' && (GetKeyState(VK_CONTROL) < 0)) {
            window.SendMessage(WM_COMMAND, IDM_TOGGLE_SEARCH);
            continue;
        }

        TranslateMessage(&message);
        DispatchMessage(&message);
    }

    return (int) message.wParam;
}
