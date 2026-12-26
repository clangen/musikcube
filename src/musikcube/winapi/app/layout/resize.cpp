#include "app/main-window.h"
#include "shared/layout/child-layout.h"

LRESULT MainWindow::OnResizeEnd(UINT, WPARAM, LPARAM, BOOL&) {
    Relayout();
    return 0;
}

LRESULT MainWindow::OnSize(UINT, WPARAM, LPARAM value, BOOL&) {
    ArrangeChildren();
    return 0;
}

void MainWindow::ArrangeToolbar(wtl::ChildLayout& layout) {
    const RECT bar = frameLayout.TabBar(m_hWnd).Bounds(!frameLayout.tabsBottom);
    constexpr int ToolbarGap = 3;
    const int gap = Scale(ToolbarGap);
    const int rightInset = Scale(4);

    // Derive the square from the already scaled strip. This keeps the top,
    // bottom and inter-button gaps identical even at fractional DPI.
    const int side = TabPaneEdge() - 2 * gap;
    const int stride = side + gap;
    HWND tools[] { settingsButton, eqButton };
    constexpr int count = _countof(tools);

    RECT strip = bar;
    strip.right -= count * stride + rightInset;
    tabs.Arrange(layout, connectionsButton, strip, frameLayout.tabsBottom);
    const int y = frameLayout.tabsBottom ? bar.bottom - gap - side : bar.top + gap;

    for (int i = 0; i < count; ++i) {
        const int x = bar.right - rightInset - side - i * stride;
        layout.Place(tools[i], x, y, side, side, {}, HWND_TOP);
    }
}

void MainWindow::ArrangeChildren() {
    wtl::ChildLayout layout(m_hWnd);
    ArrangeToolbar(layout);

    const FrameControls controls { sourcePane.Window(), status, reconnect, coverView, equalizer, equalizerHeading,
        visualsButton, this->splitters };
    if (connections && !connections->Ready()) {
        // Hide the panes in the same layout batch that expands the status
        // area. ChildLayout skips children owned by floating windows.
        for (int pane = 0; pane < PaneIndex::Count; ++pane) {
            if (pane != PaneIndex::Playback) {
                for (HWND child : PaneChildren(pane)) {
                    layout.Hide(child);
                }
            }
        }

        this->splitters.Hide(layout);
        layout.Hide(trackList.control);
        frameLayout.ArrangeDisconnected(layout, controls, transport, cover.Reveal(), connectionMessage);
        return;
    }

    layout.Hide(reconnect);
    frameLayout.Arrange(
        layout, controls, categories, trackList, transport, navigation.BrowseVisible(), showGenres, cover.Reveal());
    RequestVisible();
}

LRESULT MainWindow::OnBarDrag(UINT, WPARAM, LPARAM l, BOOL&) {
    POINT pointer { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
    const RECT bar = frameLayout.TabBar(m_hWnd).Bounds(!frameLayout.tabsBottom);
    // Only empty space reaches the frame. Tabs and buttons keep their own gestures.
    if (PtInRect(&bar, pointer)) {
        dock.drag.Begin(m_hWnd, pointer,
            wtl::Docking::Bar(
                Localize(L"library_tabs"), frameLayout.TabBar(m_hWnd),
                [this](bool top) {
                    DockTabsAtBottom(!top);
                },
                frameLayout.zoomPercent));
        return 0;
    }
    if (!library) {
        return 0;
    }

    const RECT playback = frameLayout.PlaybackBar(m_hWnd).Bounds(frameLayout.playbackTop);
    if (!frameLayout.playbackFloating && PtInRect(&playback, pointer)) {
        BeginPaneDrag(PaneIndex::Playback, pointer);
        return 0;
    }

    return 0;
}

void MainWindow::Relayout() {
    RECT rect {};
    GetClientRect(&rect);
    SendMessage(WM_SIZE, 0, MAKELPARAM(rect.right, rect.bottom));

    if (dock.floating[PaneIndex::Playback]) {
        const auto host = dock.floating[PaneIndex::Playback]->window;
        ::GetClientRect(host, &rect);
        ::SendMessageW(host, WM_SIZE, 0, MAKELPARAM(rect.right, rect.bottom));
    }
}
