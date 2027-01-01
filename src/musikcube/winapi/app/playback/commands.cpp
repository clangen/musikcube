#include "shared/controls/icon-button.h"
#include "shared/controls/label.h"
#include "app/main-window.h"
#include "shared/controls/slider.h"

void MainWindow::CreatePlayerControls() {
    transport.previous.Create(m_hWnd, CWindow::rcDefault, L"Prev", ToolbarStyle, 0, Previous);
    transport.playPause.Create(m_hWnd, CWindow::rcDefault, L"Play", ToolbarStyle, 0, PlayPause);
    transport.stop.Create(m_hWnd, CWindow::rcDefault, L"Stop", ToolbarStyle, 0, Stop);
    transport.next.Create(m_hWnd, CWindow::rcDefault, L"Next", ToolbarStyle, 0, Next);

    wtl::IconButton::Attach(this->settingsButton, wtl::IconButton::Surface::TabStrip);
    wtl::IconButton::Attach(this->eqButton, wtl::IconButton::Surface::TabStrip);
    for (HWND button : { connectionsButton.m_hWnd, visualsButton.m_hWnd, transport.previous.m_hWnd,
             transport.playPause.m_hWnd, transport.stop.m_hWnd, transport.next.m_hWnd })
    {
        wtl::IconButton::Attach(button);
    }

    scan.Create(m_hWnd, CWindow::rcDefault, L"Scan", WS_CHILD, 0, Scan);
    cancelScan.Create(m_hWnd, CWindow::rcDefault, L"Stop scan", WS_CHILD, 0, CancelScan);
    transport.shuffle.Create(m_hWnd, CWindow::rcDefault, L"Shuffle", ToolbarStyle, 0, Shuffle);
    transport.repeat.Create(m_hWnd, CWindow::rcDefault, L"Repeat", ToolbarStyle, 0, Repeat);
    transport.mute.Create(m_hWnd, CWindow::rcDefault, L"Mute", ToolbarStyle, 0, Mute);

    for (HWND button : { transport.shuffle.m_hWnd, transport.repeat.m_hWnd, transport.mute.m_hWnd }) {
        wtl::IconButton::Attach(button);
    }

    transport.position.Create(
        m_hWnd, CWindow::rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 0, Position);
    transport.volume.Create(
        m_hWnd, CWindow::rcDefault, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 0, Volume);
    constexpr DWORD readout = WS_CHILD | WS_VISIBLE | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS;
    transport.volumeLabel.Create(m_hWnd, CWindow::rcDefault, Localize(L"volume_label").c_str(), readout | SS_RIGHT);
    transport.volumePercent.Create(m_hWnd, CWindow::rcDefault, L"", readout | SS_RIGHT);
    transport.elapsed.Create(m_hWnd, CWindow::rcDefault, L"0:00", readout | SS_LEFT);
    transport.durationLabel.Create(m_hWnd, CWindow::rcDefault, L"0:00", readout | SS_RIGHT);
    coverView.Create(m_hWnd, CWindow::rcDefault, nullptr, WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, IDC_COVER);
    transport.position.SetRange(0, PlaybackPanel::SeekSteps);
    transport.volume.SetRange(0, 100);
    wtl::Slider::Attach(transport.position);
    wtl::Slider::Attach(transport.volume);
    transport.nowPlaying.Create(m_hWnd, CWindow::rcDefault, L"nothing playing",
        WS_CHILD | WS_VISIBLE | SS_OWNERDRAW | SS_NOTIFY, 0, IDC_NOW_PLAYING);
    transport.credits.Create(m_hWnd, CWindow::rcDefault, L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, IDC_CREDITS);

    for (HWND child :
        { coverView.m_hWnd, transport.nowPlaying.m_hWnd, transport.credits.m_hWnd, transport.elapsed.m_hWnd,
            transport.durationLabel.m_hWnd, transport.volumePercent.m_hWnd, transport.volumeLabel.m_hWnd })
    {
        wtl::Label::Attach(child);
    }

    for (HWND child : { transport.nowPlaying.m_hWnd, transport.credits.m_hWnd, transport.elapsed.m_hWnd,
             transport.durationLabel.m_hWnd })
    {
        CWindow(child).ModifyStyle(0, SS_NOTIFY);
        SetWindowSubclass(child, PlaybackDockInput, 1, reinterpret_cast<DWORD_PTR>(this));
    }

    status.Create(
        m_hWnd, CWindow::rcDefault, L"Opening library...", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW, 0, IDC_STATUS);
    wtl::Label::Attach(status);
}

void MainWindow::RevealPlayingTrack() {
    if (!library) {
        return;
    }

    CancelStartupReveal();
    const auto id = transport.hasActiveTrack ? transport.playingId : 0;

    if (ShowingAllTracks() && (!id || RevealTrackRow(id))) {
        KillTimer(SearchTimer);

        if (id) {
            categories.RevealCategories({ transport.playingGenre, transport.playingArtist, transport.playingAlbum });
        }

        return;
    }

    navigation.sidebar.SetCurSel(1);
    SelectSidebar(SidebarIntent::Select, id);
}

void MainWindow::CancelStartupReveal() {
    revealStartupTrack = false;
}

void MainWindow::ControlPlayback(mc_playback_command command) {
    if (this->closing || !this->connections) {
        return;
    }
    if (auto* playback = this->connections->PlaybackForTab()) {
        const auto result = playback->Control(command);
        if (result == MC_OK && command == MC_PLAYBACK_STOP) {
            this->cover.Dismiss(this->coverView);
        }
        this->Report(result);
    }
}

LRESULT MainWindow::OnPrevious(WORD, WORD, HWND, BOOL&) {
    this->ControlPlayback(MC_PLAYBACK_PREVIOUS);
    return 0;
}

LRESULT MainWindow::OnPlayPause(WORD, WORD, HWND, BOOL&) {
    if (transport.hasActiveTrack) {
        ControlPlayback(MC_PLAYBACK_TOGGLE_PAUSE);
    }
    else {
        PlayRow(0);
    }
    return 0;
}

LRESULT MainWindow::OnStop(WORD, WORD, HWND, BOOL&) {
    this->ControlPlayback(MC_PLAYBACK_STOP);
    return 0;
}

LRESULT MainWindow::OnNext(WORD, WORD, HWND, BOOL&) {
    this->ControlPlayback(MC_PLAYBACK_NEXT);
    return 0;
}

LRESULT MainWindow::OnShuffle(WORD, WORD, HWND, BOOL&) {
    this->ControlPlayback(MC_PLAYBACK_TOGGLE_SHUFFLE);
    return 0;
}

LRESULT MainWindow::OnRepeat(WORD, WORD, HWND, BOOL&) {
    this->ControlPlayback(MC_PLAYBACK_TOGGLE_REPEAT);
    return 0;
}

LRESULT MainWindow::OnMute(WORD, WORD, HWND, BOOL&) {
    this->ControlPlayback(MC_PLAYBACK_TOGGLE_MUTE);
    return 0;
}

LRESULT MainWindow::OnTransportDraw(int, LPNMHDR header, BOOL&) {
    return wtl::Slider::Draw(*reinterpret_cast<NMCUSTOMDRAW*>(header));
}

LRESULT MainWindow::OnScroll(UINT, WPARAM event, LPARAM control, BOOL&) {
    if (control) {
        ::InvalidateRect((HWND) control, nullptr, FALSE);
    }

    if (this->closing || !this->connections) {
        return 0;
    }
    auto* playback = this->connections->PlaybackForTab();
    if (!playback) {
        return 0;
    }

    const HWND slider = reinterpret_cast<HWND>(control);
    if (slider && (slider == this->transport.position.m_hWnd || slider == this->mini.Slider())) {
        auto playbackState = playback->State();

        if (playbackState && playbackState->duration > 0) {
            const auto step = ::SendMessageW(slider, TBM_GETPOS, 0, 0);
            const double target = playbackState->duration * step / double(PlaybackPanel::SeekSteps);

            /* the mouse and keyboard both finish with TB_ENDTRACK. line
            and page notifications only preview the new position. */
            if (LOWORD(event) != TB_ENDTRACK) {
                if (slider == this->transport.position.m_hWnd) {
                    this->transport.elapsed.SetWindowText(PlaybackPanel::Time(target).c_str());
                }
                this->mini.Update();
            }
            else {
                const auto result = playback->Seek(target);
                if (result == MC_OK) {
                    playbackState->position = target;
                }
                this->transport.DisplayTime(*playbackState);
                this->mini.Update();
                this->Report(result);
            }
        }
    }
    else if ((HWND) control == transport.volume.m_hWnd) {
        const int percent = transport.volume.GetPos();
        transport.DisplayVolume(percent);
        this->Report(playback->SetVolume(percent / 100.0));
    }

    return 0;
}

LRESULT MainWindow::OnCoverReady(UINT, WPARAM, LPARAM, BOOL&) {
    cover.Complete(coverView);
    return 0;
}

void MainWindow::ReadCover() {
    if (closing || !session.playback) {
        return;
    }

    try {
        if (auto* playback = this->connections->PlaybackForTab()) {
            this->cover.Read(*this->session.musikcore, *playback, this->coverView);
        }
        else {
            this->cover.Dismiss(this->coverView);
        }
    }
    catch (const api::Error& error) {
        this->Report(error.Result());
    }
}

void MainWindow::UpdatePlayback() {
    if (closing || !session.playback) {
        return;
    }

    try {
        const bool playing = this->transport.isPlaying;
        const bool available = this->transport.available;
        auto previousId = transport.playingId;
        auto hadActiveTrack = transport.hasActiveTrack;
        const auto previousLength = this->transport.ClockLength();
        const bool hadTrackLine = transport.hasMetadata || transport.loadingTrack;
        this->transport.Update(
            *this->session.musikcore, this->connections->PlaybackForTab(), this->m_hWnd, this->status);

        if (playing != this->transport.isPlaying || available != this->transport.available) {
            this->UpdateTaskbar();
        }

        this->mini.Update();
        this->SyncMeters();

        if ((transport.hasMetadata || transport.loadingTrack) != hadTrackLine ||
            previousLength != this->transport.ClockLength())
        {
            Relayout();
        }

        // Only the library view needs track highlighting and startup selection.
        if (!library) {
            return;
        }

        if (transport.playingId != previousId || transport.hasActiveTrack != hadActiveTrack) {
            for (auto* list : { &trackList.control, &categories.artists, &categories.albums, &categories.genres }) {
                list->Invalidate(FALSE);
            }
        }

        RevealStartupTrack();
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }
}

void MainWindow::PlaySelection() {
    PlayRow(trackList.control.GetNextItem(-1, LVNI_SELECTED));
}

void MainWindow::PlayRow(int row) {
    if (closing || !connections || !connections->Ready() || !trackList.window || row < 0 ||
        row >= trackList.control.GetItemCount())
    {
        return;
    }

    const auto sourceRow = trackList.SourceRow(row);
    if (navigation.showQueue) {
        if (visibleQueue) {
            const auto result = session.playback->PlayQueueEntry(*visibleQueue, sourceRow);
            if (result == MC_ERROR_NOT_FOUND) {
                session.activityLog.Append(Localize(L"queue_track_unavailable"));
            }
            else {
                Report(result);
            }
        }
    }
    else {
        Report(session.playback->Play(trackList.window->Result(), sourceRow));
    }
}

void MainWindow::UpdatePlaybackClock() {
    if (closing || !session.playback) {
        return;
    }

    try {
        if (auto* playback = this->connections->PlaybackForTab()) {
            if (auto state = playback->State()) {
                const auto previousLength = this->transport.ClockLength();
                this->transport.DisplayTime(*state);
                if (previousLength != this->transport.ClockLength()) {
                    this->Relayout();
                }
                this->mini.Update();
            }
        }
    }
    catch (const api::Error& error) {
        Report(error.Result());
    }
}
