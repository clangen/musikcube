#include "app/main-window.h"
#include "app/dialogs/dialogs.h"
#include "app/playback/transport-layout.h"


std::vector<HWND> MainWindow::PaneChildren(int index) {
    switch (index) {
        case PaneIndex::Genres:
            return { categories.genreHeading, categories.genres };
        case PaneIndex::Artists:
            return { categories.artistHeading, categories.artists };
        case PaneIndex::Albums:
            return { categories.albumHeading, categories.albums };
        case PaneIndex::Equalizer:
            return { equalizerHeading, equalizer };
        case PaneIndex::Sources:
            return { sourcePane.Window() };
        default:
            return { transport.shuffle, transport.repeat, transport.mute, visualsButton, transport.previous,
                transport.playPause, transport.stop, transport.next, transport.nowPlaying, transport.credits,
                transport.elapsed, transport.position, transport.durationLabel, transport.volumeLabel, transport.volume,
                transport.volumePercent, coverView };
    }
}

DockItem MainWindow::PaneItem(int index) {
    const DockItem items[] { DockItem::Genres, DockItem::Artists, DockItem::Albums, DockItem::Equalizer,
        DockItem::Sources, DockItem::Playback };
    return items[index];
}

void MainWindow::UnhostPane(int index) {
    if (!dock.floating[index]) {
        return;
    }

    auto pane = std::move(dock.floating[index]);

    pane->Detach();
    if (!closing) {
        SetFonts();
    }

    if (index == PaneIndex::Playback) {
        frameLayout.playbackFloating = false;
    }
}

void MainWindow::DockFloating(int index) {
    if (!dock.floating[index]) {
        return;
    }

    if (index == PaneIndex::Playback) {
        UnhostPane(index);
    }
    else {
        const SIZE originalSize = DockPaneSize(index);
        UnhostPane(index);
        frameLayout.tree.Move(PaneItem(index), DockItem::Tracks, DockEdge::Left, originalSize);
    }
    CommitDocking();
}

const wchar_t* MainWindow::PaneTitle(int index) {
    static const wchar_t* titles[] { L"Genres", L"Artists", L"Albums", L"Equalizer", L"Sources", L"Playback" };
    return titles[index];
}

SIZE MainWindow::DockPaneSize(int index) {
    if (!dock.floating[index]) {
        const RECT bounds = frameLayout.tree.Bounds(PaneItem(index));

        if (!IsRectEmpty(&bounds)) {
            return { bounds.right - bounds.left, bounds.bottom - bounds.top };
        }
    }

    if (const auto& pane = dock.floating[index]) {
        return pane->ContentSize(frameLayout.zoomPercent);
    }
    const RECT bounds = wtl::FloatingPane::VisibleBounds(PaneChildren(index));
    return { frameLayout.Logical(m_hWnd, bounds.right - bounds.left),
        frameLayout.Logical(m_hWnd, bounds.bottom - bounds.top) };
}

void MainWindow::FloatPane(int index, POINT point) {
    if (dock.floating[index]) {
        return;
    }

    auto pane = std::make_unique<wtl::FloatingPane>();
    pane->movingMessage = FloatingMoving;
    pane->movedMessage = FloatingMoved;
    pane->closeMessage = FloatingClose;
    // A detached pane follows its own monitor even when the main frame stays put.
    pane->scale = [this, host = pane.get()](int value) {
        return frameLayout.Pixels(host->window, value);
    };

    pane->font = [this, host = pane.get()] {
        return FontFor(host->window);
    };

    pane->dpiChanged = [this] {
        SetFonts();
    };

    pane->fixedHeadingHeight = index < PaneIndex::Sources ? FrameLayout::HeadingHeight : 0;

    if (index == PaneIndex::Equalizer) {
        pane->minimumClient = [this, host = pane.get()] {
            auto size = EqualizerMinimum(this->equalizer);
            size.cy += host->scale(FrameLayout::HeadingHeight);
            return size;
        };
    }

    if (index == PaneIndex::Playback) {
        pane->clientHeight = [this, host = pane.get()](int width) {
            const int logicalWidth = frameLayout.Logical(host->window, width);
            const int height = logicalWidth < TransportLayout::CompactThreshold ? TransportLayout::CompactHeight
                                                                                : FrameLayout::PlaybackHeight;
            return host->scale(wtl::FloatingPane::HeaderHeight + height);
        };

        pane->arrangeContent = [this](wtl::ChildLayout& layout, int header) {
            frameLayout.ArrangeFloatingPlayback(layout, header, coverView, visualsButton, transport, cover.Reveal());
        };
    }

    pane->index = index;
    if (!pane->Create(
            m_hWnd, point, PaneTitle(index), PaneChildren(index), index >= PaneIndex::Sources, frameLayout.zoomPercent))
    {
        return;
    }

    dock.floating[index] = std::move(pane);
    if (index == PaneIndex::Playback) {
        frameLayout.playbackFloating = true;
    }
    else {
        frameLayout.tree.Remove(PaneItem(index));
    }

    SetFonts();
    dock.floating[index]->RefreshLayout();
    dock.floating[index]->frame.Show(SW_SHOWNOACTIVATE);
    Relayout();
}

LRESULT MainWindow::OnFloatingMove(UINT, WPARAM index, LPARAM l, BOOL&) {
    if (index < dock.floating.size() && dock.floating[index]) {
        dock.drag.TrackFloating(m_hWnd, { GET_X_LPARAM(l), GET_Y_LPARAM(l) }, PanePreview(static_cast<int>(index)));
    }
    return 0;
}

LRESULT MainWindow::OnFloatingMoveEnd(UINT, WPARAM index, LPARAM, BOOL&) {
    if (index < dock.floating.size() && dock.floating[index]) {
        dock.drag.FinishFloating();
    }
    return 0;
}

LRESULT MainWindow::OnPaneView(WORD, WORD id, HWND, BOOL&) {
    int pane = id - IDM_VIEW_GENRES;

    if (pane == PaneIndex::Genres) {
        showGenres = true;
    }

    if (!frameLayout.tree.Contains(PaneItem(pane))) {
        frameLayout.tree.Move(PaneItem(pane), DockItem::Tracks, DockEdge::Top);
    }

    CommitDocking();
    return 0;
}

LRESULT MainWindow::OnResetLayout(WORD, WORD, HWND, BOOL&) {
    for (int i = 0; i < static_cast<int>(dock.floating.size()); ++i) {
        UnhostPane(i);
    }

    if (equalizer) {
        ::DestroyWindow(equalizer);
        equalizer = nullptr;
    }

    equalizerHeading.ShowWindow(SW_HIDE);
    showGenres = true;
    dock.hoverDockMenu = dock.pressedDockMenu = -1;
    frameLayout.ResetDocking();
    CommitDocking();

    for (HWND heading :
        { categories.genreHeading.m_hWnd, categories.artistHeading.m_hWnd, categories.albumHeading.m_hWnd })
    {
        ::InvalidateRect(heading, nullptr, FALSE);
    }

    return 0;
}

void MainWindow::HidePane(int pane) {
    if (dock.floating[pane]) {
        UnhostPane(pane);
    }

    frameLayout.tree.Remove(PaneItem(pane));

    if (pane == PaneIndex::Equalizer && equalizer) {
        ::DestroyWindow(equalizer);
        equalizer = nullptr;
    }

    CommitDocking();
}

LRESULT MainWindow::OnDockCommand(WORD, WORD id, HWND, BOOL&) {
    if (id == IDM_DOCK_SOURCES) {
        frameLayout.sourcesRight = !frameLayout.sourcesRight;

        const SIZE size = DockPaneSize(PaneIndex::Sources);
        UnhostPane(PaneIndex::Sources);
        frameLayout.tree.MoveToRoot(
            DockItem::Sources, frameLayout.sourcesRight ? DockEdge::Right : DockEdge::Left, size);
    }
    else if (id == IDM_DOCK_TABS) {
        DockTabsAtBottom(!frameLayout.tabsBottom);
        return 0;
    }
    else {
        frameLayout.playbackTop = !frameLayout.playbackTop;

        UnhostPane(PaneIndex::Playback);
    }

    CommitDocking();
    return 0;
}

void MainWindow::CommitDocking() {
    Relayout();
    eqButton.Invalidate(FALSE);
    SaveDocking();
}

void MainWindow::SaveDocking() {
    const auto isFloating = [](const auto& pane) {
        return bool(pane);
    };

    const bool floating = std::any_of(dock.floating.begin(), dock.floating.end(), isFloating);
    if (!frameLayout.SaveDocking(!floating)) {
        session.activityLog.Append(L"Could not save the docking layout.");
    }
}

LRESULT MainWindow::OnFloatingClose(UINT, WPARAM index, LPARAM, BOOL&) {
    if (index < dock.floating.size()) {
        DockFloating(static_cast<int>(index));
    }

    return 0;
}
