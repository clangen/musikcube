#include "app/main-window.h"
#include "shared/theme/menu.h"
#include "shared/controls/label.h"
#include "shared/drawing/icon-cache.h"

namespace {
    constexpr int HeadingMenuWidth = 22;
}

void MainWindow::DockTabsAtBottom(bool bottom) {
    if (frameLayout.tabsBottom == bottom) {
        return;
    }
    frameLayout.tabsBottom = bottom;
    CommitDocking();
}

void MainWindow::BeginPaneDrag(int index, POINT point) {
    dock.drag.Begin(m_hWnd, point, PanePreview(index), [this, index](POINT outside) {
        FloatPane(index, outside);
    });
}

wtl::Docking::Preview MainWindow::PanePreview(int index) {
    if (index == PaneIndex::Playback) {
        return wtl::Docking::Bar(
            PaneTitle(index), frameLayout.PlaybackBar(m_hWnd),
            [this](bool top) {
                UnhostPane(PaneIndex::Playback);
                frameLayout.playbackTop = top;
                CommitDocking();
            },
            frameLayout.zoomPercent);
    }

    return wtl::Docking::Pane(
        PaneTitle(index), frameLayout.tree, PaneItem(index), DockPaneSize(index),
        [this](DockTree& next) {
            frameLayout.ArrangeDockTree(next, m_hWnd, this->equalizer, showGenres, navigation.BrowseVisible());
        },
        [this, index](DockTree next) {
            UnhostPane(index);
            frameLayout.tree = std::move(next);
            CommitDocking();
        },
        frameLayout.zoomPercent);
}

void MainWindow::AttachDockHeading(HWND heading) {
    int category = PaneIndex::Equalizer;
    if (heading == categories.genreHeading) {
        category = PaneIndex::Genres;
    }
    else if (heading == categories.artistHeading) {
        category = PaneIndex::Artists;
    }
    else if (heading == categories.albumHeading) {
        category = PaneIndex::Albums;
    }

    SetWindowSubclass(heading, CategoryDockInput, category, reinterpret_cast<DWORD_PTR>(this));
    wtl::Label::Attach(heading, [this, category](HWND hwnd, HDC dc, RECT bounds) {
        const auto& palette = wtl::Theme::Current();
        const bool categoryHeading = category < PaneIndex::CategoryCount;
        SetDCBrushColor(dc, categoryHeading ? palette.sectionHeading : palette.heading);
        FillRect(dc, &bounds, (HBRUSH) GetStockObject(DC_BRUSH));
        SetBkMode(dc, TRANSPARENT);
        const bool filtered = categoryHeading && categories.HasNameFilter(static_cast<CategoryField>(category));
        SetTextColor(dc, filtered ? palette.filterText : palette.headingText);
        SelectObject(dc, (HFONT)::SendMessageW(hwnd, WM_GETFONT, 0, 0));
        wchar_t title[80] {};
        ::GetWindowTextW(hwnd, title, 80);
        RECT text = bounds;
        // Category rows start inside the list's WS_BORDER.
        text.left += frameLayout.Pixels(hwnd, categoryHeading ? FrameLayout::ListTextInset : 6);
        if (categoryHeading) {
            text.left += GetSystemMetricsForDpi(SM_CXBORDER, GetDpiForWindow(hwnd));
        }
        text.right -= frameLayout.Pixels(hwnd, HeadingMenuWidth);
        DrawTextW(dc, title, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT button = bounds;
        button.left = std::max(button.left, button.right - frameLayout.Pixels(hwnd, 19));

        if (dock.hoverDockMenu == category) {
            RECT highlight = button;
            InflateRect(&highlight, -frameLayout.Pixels(hwnd, 2), -frameLayout.Pixels(hwnd, 2));
            SetDCBrushColor(dc, dock.pressedDockMenu == category ? palette.dockPressed : palette.dockHover);
            FillRect(dc, &highlight, (HBRUSH) GetStockObject(DC_BRUSH));
        }

        const int cx = (button.left + button.right) / 2;
        const int cy = (button.top + button.bottom) / 2;
        const int size = frameLayout.Pixels(hwnd, 12);
        DrawIconEx(dc, cx - size / 2, cy - size / 2, wtl::LoadThemedIcon(L"pan-down", size), size, size, 0, nullptr,
            DI_NORMAL);
    });
}

LRESULT CALLBACK MainWindow::CategoryDockInput(
    HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto& self = *reinterpret_cast<MainWindow*>(data);
    const int category = static_cast<int>(id);
    if (message == WM_MOUSEMOVE) {
        RECT bounds {};
        ::GetClientRect(hwnd, &bounds);
        POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        bool over =
            PtInRect(&bounds, point) && point.x >= bounds.right - self.frameLayout.Pixels(hwnd, HeadingMenuWidth);
        int next = over ? category : -1;

        if (self.dock.hoverDockMenu != next) {
            self.dock.hoverDockMenu = next;
            ::InvalidateRect(hwnd, nullptr, FALSE);
        }

        TRACKMOUSEEVENT track { sizeof(track), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&track);
    }

    if (message == WM_MOUSELEAVE && self.dock.hoverDockMenu == category) {
        self.dock.hoverDockMenu = -1;
        ::InvalidateRect(hwnd, nullptr, FALSE);
    }

    if (message == WM_CAPTURECHANGED && self.dock.pressedDockMenu == category) {
        self.dock.pressedDockMenu = -1;
        ::InvalidateRect(hwnd, nullptr, FALSE);
    }

    if (message == WM_LBUTTONUP && self.dock.pressedDockMenu == category) {
        RECT bounds {};
        ::GetClientRect(hwnd, &bounds);
        POINT pointer { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        bool activate =
            PtInRect(&bounds, pointer) && pointer.x >= bounds.right - self.frameLayout.Pixels(hwnd, HeadingMenuWidth);
        self.dock.pressedDockMenu = -1;
        ReleaseCapture();
        ::InvalidateRect(hwnd, nullptr, FALSE);

        if (activate) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, Localize(L"hide").c_str());
            POINT point { bounds.right, bounds.bottom };
            ::ClientToScreen(hwnd, &point);
            int command = wtl::Theme::TrackMenu(menu, TPM_RETURNCMD | TPM_RIGHTALIGN, point.x, point.y, self);
            DestroyMenu(menu);

            if (command == 1) {
                self.HidePane(category);
            }
        }

        return 0;
    }

    if (message == WM_LBUTTONDOWN) {
        RECT bounds {};
        ::GetClientRect(hwnd, &bounds);

        if (GET_X_LPARAM(l) >= bounds.right - self.frameLayout.Pixels(hwnd, HeadingMenuWidth)) {
            self.dock.hoverDockMenu = self.dock.pressedDockMenu = category;
            ::SetCapture(hwnd);
            ::InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        if (self.dock.floating[category]) {
            ReleaseCapture();
            POINT screen {};
            GetCursorPos(&screen);
            ::SendMessageW(
                self.dock.floating[category]->window, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(screen.x, screen.y));
            return 0;
        }

        POINT pointer { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        ::MapWindowPoints(hwnd, self.m_hWnd, &pointer, 1);
        self.BeginPaneDrag(category, pointer);
        return 0;
    }

    return DefSubclassProc(hwnd, message, w, l);
}

LRESULT CALLBACK MainWindow::PlaybackDockInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
    if (message == WM_LBUTTONDOWN) {
        auto& self = *reinterpret_cast<MainWindow*>(data);
        POINT point { GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        ::MapWindowPoints(hwnd, self.m_hWnd, &point, 1);
        self.BeginPaneDrag(PaneIndex::Playback, point);
        return 0;
    }

    return DefSubclassProc(hwnd, message, w, l);
}
