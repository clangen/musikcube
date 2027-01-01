#include "app/settings/theme-settings.h"
#include "main-window.h"
#include "shared/layout/window-placement.h"
#include "shared/controls/icon-button.h"
#include "shared/controls/sidebar.h"
#include "shared/layout/measure.h"
#include "shared/controls/list-view.h"
#include "shared/theme/menu.h"
#include "app/library/summary-bar.h"
#include "shared/drawing/panel.h"
#include "shared/theme/caption-theme.h"
#include "shared/drawing/icon-cache.h"

void MainWindow::SetWindowIcons() {
    const UINT dpi = GetDpiForWindow(m_hWnd);
    SetIcon(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_MUSIKCUBE), IMAGE_ICON,
                GetSystemMetricsForDpi(SM_CXSMICON, dpi), GetSystemMetricsForDpi(SM_CYSMICON, dpi), LR_SHARED)),
        FALSE);
    SetIcon(static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_MUSIKCUBE), IMAGE_ICON,
                GetSystemMetricsForDpi(SM_CXICON, dpi), GetSystemMetricsForDpi(SM_CYICON, dpi), LR_SHARED)),
        TRUE);
}

void MainWindow::CreateToolbar() {
    SetWindowIcons();
    connectionsButton.Create(m_hWnd, rcDefault, Localize(L"connections").c_str(), ToolbarStyle, 0, IDC_CONNECTIONS);
    settingsButton.Create(m_hWnd, rcDefault, L"Settings", ToolbarStyle, 0, IDC_SETTINGS);
    eqButton.Create(m_hWnd, rcDefault, L"Equalizer", ToolbarStyle, 0, IDC_EQUALIZER);
    visualsButton.Create(m_hWnd, rcDefault, L"Visualizers", ToolbarStyle, 0, IDC_VISUALIZERS);
    libraryChoice.Create(m_hWnd, CWindow::rcDefault, nullptr,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPCHILDREN | TCS_FIXEDWIDTH | TCS_TOOLTIPS, 0, IDC_LIBRARY_CHOICE);

    tabs.Attach(
        libraryChoice,
        [this](int index) {
            if (index >= 0 && static_cast<size_t>(index) < libraryTabs.size() && libraryTabs[index] != DefaultLocalLibrary) {
                PostMessage(CloseLibraryTab, libraryTabs[index]);
            }
        },
        [this](int index) {
            SelectLibraryTab(index);
        },
        [this](int from, int to) {
            MoveLibraryTab(from, to);
        },
        [this](int index) {
            if (index >= 0 && static_cast<size_t>(index) < libraryTabs.size() && libraryTabs[index] != DefaultLocalLibrary) {
                ShowLibraryTabMenu(libraryTabs[index]);
            }
        });
}

void MainWindow::ApplyTheme() {
    this->ApplyCaptionTheme();
    wtl::Theme::ApplyNativeControls(this->m_hWnd);

    for (HWND list :
        { categories.genres.m_hWnd, categories.artists.m_hWnd, categories.albums.m_hWnd, trackList.control.m_hWnd })
    {
        if (!::IsWindow(list)) {
            continue;
        }

        wtl::ListView::ApplyTheme(list);
    }
    frame.SetAcrylic(AcrylicEnabled());

    if (libraryChoice.IsWindow()) {
        tabs.Invalidate();
        transport.toolIcons.Refresh();
        this->UpdateTaskbar();
    }

    if (::IsWindow(equalizer)) {
        wtl::Theme::ApplyCaption(equalizer);
    }

    session.activityLog.ApplyTheme();

    for (auto& pane : dock.floating) {
        if (pane && ::IsWindow(pane->window)) {
            wtl::Theme::ApplyCaption(pane->window);
            wtl::Theme::ApplyNativeControls(pane->window);
            ::RedrawWindow(pane->window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        }
    }

    ::RedrawWindow(m_hWnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
}

LRESULT MainWindow::OnTheme(UINT, WPARAM, LPARAM, BOOL& handled) {
    wtl::Theme::Refresh();
    this->ApplyTheme();
    this->mini.Dismiss(true);
    if (this->tray.CloseToTray()) {
        this->tray.RefreshIcon();
    }
    handled = FALSE;
    return 0;
}

int MainWindow::Scale(int v) const {
    return frameLayout.Pixels(m_hWnd, v);
}

HFONT MainWindow::FontFor(HWND control, bool bold) {
    constexpr int FontSizePoints = 8;
    const auto scale = wtl::DisplayScale::For(control, frameLayout.zoomPercent);
    const int height = scale.FontHeight(FontSizePoints);
    auto& font = fonts[{ height, bold }];

    if (!font) {
        LOGFONTW face {};
        face.lfHeight = height;
        face.lfWeight = bold ? FW_BOLD : FW_NORMAL;
        wcscpy_s(face.lfFaceName, L"Tahoma");
        font.CreateFontIndirect(&face);
    }

    return font;
}

namespace {
    int SidebarWidth(HWND list, HFONT bold, int size) {
        /* measure the built-in rows once per font change. leave room for
        the source chevron and the plus button even before any playlists load. */
        const wtl::TextMetrics metrics(list, bold);
        const wtl::SidebarMetrics row(size);
        const auto buttons = [&](wtl::SidebarChevron chevron) {
            return -wtl::SidebarButtons(list, {}, size, { chevron, wtl::SidebarAction::Add }).textRight;
        };
        const int source = buttons(wtl::SidebarChevron::Collapsed);
        const int add = buttons(wtl::SidebarChevron::None);
        int width = 0;
        const auto fit = [&](const wchar_t* key, int inset) {
            width = std::max(width, inset + metrics.Width(Localize(key)));
        };
        fit(L"playlists", row.iconLeft + add);
        for (auto key : { L"library", L"browse_by_source" }) {
            fit(key, row.iconLeft);
        }
        for (auto key : { L"all_tracks", L"now_playing", L"search_prompt" }) {
            fit(key, row.textLeft);
        }
        for (auto key : { L"music_files", L"audio_cd", L"audio_cds", L"tracker_modules", L"game_music" }) {
            fit(key, row.textLeft + source);
        }
        return width;
    }
}

void MainWindow::MeasureTrackColumns() {
    this->trackList.MeasureColumns(this->boldFont,
        Scale(FrameLayout::ListTextInset) + Scale(FrameLayout::ListTextEndInset), this->summary.MinuteDigits());
}

void MainWindow::SetFonts() {
    sourcePane.SetZoom(frameLayout.zoomPercent);
    const HFONT regularFont = FontFor(m_hWnd);
    boldFont = FontFor(m_hWnd, true);

    for (HWND control : { connectionsButton.m_hWnd, settingsButton.m_hWnd, eqButton.m_hWnd, visualsButton.m_hWnd,
             libraryChoice.m_hWnd, transport.elapsed.m_hWnd, transport.durationLabel.m_hWnd,
             transport.volumeLabel.m_hWnd, transport.volumePercent.m_hWnd, navigation.sidebar.m_hWnd,
             navigation.search.m_hWnd, trackList.control.m_hWnd, transport.previous.m_hWnd, transport.playPause.m_hWnd,
             transport.stop.m_hWnd, transport.next.m_hWnd, scan.m_hWnd, cancelScan.m_hWnd, transport.shuffle.m_hWnd,
             transport.repeat.m_hWnd, transport.mute.m_hWnd, transport.nowPlaying.m_hWnd, transport.credits.m_hWnd,
             reconnect.m_hWnd, this->editConnection.m_hWnd, categories.genres.m_hWnd, categories.genreHeading.m_hWnd,
             equalizerHeading.m_hWnd, categories.artists.m_hWnd, categories.albums.m_hWnd,
             categories.artistHeading.m_hWnd, categories.albumHeading.m_hWnd })
    {
        const auto font = FontFor(control);
        if (reinterpret_cast<HFONT>(::SendMessageW(control, WM_GETFONT, 0, 0)) != font) {
            ::SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
    }

    this->MeasureTrackColumns();
    status.SetFont(boldFont);
    tabs.SetMetrics(frameLayout.zoomPercent, TabPaneEdge());
    this->tabs.FitItems();
    connectionMessage.SetFonts(regularFont, Scale(16), Scale(13), Scale(5));

    // The themes include native 16, 20, 24, 28 and 32 px icons. Round the
    // inset when centering so we don't resample the icon to fit the button.
    constexpr int IconSize = 16;
    const int sidebar = SidebarWidth(this->navigation.sidebar, FontFor(this->navigation.sidebar, true),
        this->frameLayout.Pixels(this->navigation.sidebar, IconSize));
    this->frameLayout.sourceWidth = this->frameLayout.Logical(this->navigation.sidebar, sidebar) + 1;
    transport.toolIcons.Resize(frameLayout.Pixels(transport.playPause, IconSize), Scale(IconSize));
    navigation.sidebar.SetItemHeight(0, frameLayout.Pixels(navigation.sidebar, 26));

    if (navigation.playlistEditor) {
        const bool selected = navigation.playlistEditRow == navigation.sidebar.GetCurSel();
        const auto font = FontFor(navigation.sidebar, selected);
        ::SendMessageW(navigation.playlistEditor, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        PositionPlaylistEditor();
    }

    PositionSearch();
}

void MainWindow::Zoom(int delta) {
    constexpr int minZoom = 70;
    constexpr int maxZoom = 180;
    constexpr int defaultZoom = 100;

    const int previous = frameLayout.zoomPercent;
    const int next = delta ? std::clamp(previous + delta, minZoom, maxZoom) : defaultZoom;
    if (next == previous) {
        return;
    }

    frameLayout.zoomPercent = next;
    SetFonts();
    windowZoom.Resize(m_hWnd, previous, next);
    // The client size may stay fixed when maximized or at the screen limits.
    ArrangeChildren();

    for (auto& pane : dock.floating) {
        if (pane) {
            pane->RefreshLayout();
        }
    }
}

LRESULT MainWindow::OnDpi(UINT, WPARAM, LPARAM l, BOOL&) {
    SetWindowIcons();
    SetFonts();
    wtl::ApplyDpiBounds(m_hWnd, l);
    this->UpdateTaskbar();
    if (this->tray.CloseToTray()) {
        this->tray.RefreshIcon();
    }

    // A DPI change can leave a maximized window at its previous pixel size.
    ArrangeChildren();
    RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
    return 0;
}

int MainWindow::TabPaneEdge() const {
    return Scale(FrameLayout::ToolbarHeight) - Scale(4);
}

LRESULT MainWindow::OnMenuChar(UINT, WPARAM key, LPARAM menu, BOOL& handled) {
    LRESULT result = 0;

    if (wtl::Theme::MenuChar(reinterpret_cast<HMENU>(menu), LOWORD(key), result)) {
        return result;
    }

    handled = FALSE;
    return 0;
}

LRESULT MainWindow::OnMeasureItem(UINT, WPARAM id, LPARAM value, BOOL& handled) {
    if (wtl::Theme::MeasureMenu(*reinterpret_cast<MEASUREITEMSTRUCT*>(value))) {
        return TRUE;
    }

    if (id != Sidebar) {
        handled = FALSE;
        return 0;
    }

    reinterpret_cast<MEASUREITEMSTRUCT*>(value)->itemHeight = Scale(26);

    return TRUE;
}

LRESULT MainWindow::OnDrawItem(UINT, WPARAM id, LPARAM value, BOOL& handled) {
    auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(value);

    if (wtl::Theme::DrawMenu(*item)) {
        return TRUE;
    }

    if (id == IDC_CONNECTIONS) {
        tabs.DrawAddButton(*item);
        return TRUE;
    }

    if ((id >= IDC_SETTINGS && id <= IDC_VISUALIZERS) || (id >= Previous && id <= Next) || id == Shuffle ||
        id == Repeat || id == Mute)
    {
        const bool highlighted = (id == PlayPause && transport.hasActiveTrack) ||
            (id == Shuffle && transport.shuffleActive) || (id == Repeat && transport.repeatActive) ||
            (id == Mute && transport.muteActive);
        wtl::IconButton::Draw(*item, transport.toolIcons.Size(item->hwndItem), highlighted);

        return TRUE;
    }

    if (id == IDC_CREDITS || id == IDC_NOW_PLAYING) {
        transport.DrawTrackInfo(*item, FontFor(item->hwndItem), FontFor(item->hwndItem, true));

        return TRUE;
    }

    if (id == IDC_COVER) {
        wtl::PaintOpaque(item->hwndItem, item->hDC, item->rcItem, [&](HDC dc) {
            cover.Draw(dc, item->rcItem);
        });

        return TRUE;
    }

    if (id == IDC_STATUS) {
        if (connections && !connections->Ready()) {
            connectionMessage.Draw(item->hwndItem, item->hDC, item->rcItem);
            return TRUE;
        }

        wchar_t caption[512] {};
        status.GetWindowText(caption, _countof(caption));
        bool showSpectrum = trackList.window && trackList.window->Result().Size();
        DrawSummaryBar(
            item->hwndItem, item->hDC, item->rcItem, boldFont, caption, showSpectrum ? &transport.spectrum : nullptr);

        return TRUE;
    }

    if (id != Sidebar) {
        handled = FALSE;
        return 0;
    }

    const int row = static_cast<int>(item->itemID);
    const bool heading = navigation.IsSidebarHeading(row);
    const wchar_t* kind = L"view-media-playlist";

    if (row == 1) {
        kind = L"view-media-track";
    }
    else if (row == Navigation::NowPlayingRow) {
        kind = L"view-media-queue";
    }
    else if (row == Navigation::SearchRow) {
        kind = L"edit-find";
    }
    else if (row >= 0 && size_t(row) < navigation.sidebarRows.size() && navigation.sidebarRows[row].source >= 0) {
        const auto& label = navigation.sourceEntries[navigation.sidebarRows[row].source].second;
        kind = label == L"Audio CDs" || label == L"Audio CD" ? L"media-optical-audio" : L"folder";
    }
    else if (int index = navigation.PlaylistIndex(row);
        index >= 0 && navigation.playlists[index].kind == MC_PLAYLIST_SMART)
    {
        kind = L"lightbulb";
    }

    const int size = frameLayout.Pixels(item->hwndItem, 16);

    using State = wtl::SidebarButtonState;
    const auto state = row == navigation.hoverActionRow
        ? (row == navigation.pressedActionRow ? State::ActionPressed : State::ActionHover)
        : row == navigation.hoverChevronRow ? State::ChevronHover
                                            : State::None;

    using Content = wtl::SidebarContent;
    auto content = Content::Label;
    if (row == Navigation::SearchRow) {
        if (navigation.editingSearch) {
            content = Content::SearchEditor;
        }
        else if (navigation.search.GetWindowTextLength()) {
            content = Content::AcceptedSearch;
        }
    }
    else if (navigation.playlistEditor && row == navigation.playlistEditRow) {
        content = Content::PlaylistEditor;
    }

    return wtl::DrawSidebarItem(*item, heading, FontFor(item->hwndItem, true),
        heading ? nullptr : wtl::LoadThemedIcon(kind, size), navigation.RowMetrics(row, size),
        row == navigation.dropPlaylistRow, row == navigation.hoverSidebarRow, navigation.ActionsForRow(row), state,
        content);
}

LRESULT MainWindow::OnStaticColor(UINT, WPARAM dc, LPARAM control, BOOL&) {
    bool caption = (HWND) control == categories.artistHeading || (HWND) control == categories.albumHeading ||
        (HWND) control == categories.genreHeading || (HWND) control == equalizerHeading;
    auto color = caption ? wtl::Theme::Current().heading : wtl::Theme::Current().background;
    SetTextColor((HDC) dc, caption ? wtl::Theme::Current().headingText : wtl::Theme::Current().foreground);
    SetBkColor((HDC) dc, color);
    SetDCBrushColor((HDC) dc, color);

    return (LRESULT) GetStockObject(DC_BRUSH);
}
