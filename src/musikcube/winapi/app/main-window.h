#pragma once
#include "shared/wtl-controls.h"
#include "shared/drawing/frame.h"
#include "shared/controls/tab-strip.h"
#include "shared/layout/child-layout.h"
#include "shared/layout/window-placement.h"
#include "shared/theme/theme.h"
#include "shared/text/encoding.h"
#include "session.h"
#include "app/tray.h"
#include "app/playback/mini-player.h"
#include "app/navigation/navigation.h"
#include "app/library/track-selection.h"
#include "../../shared/queue-removal.h"
#include "app/layout/dock-controller.h"
#include "app/library/category-browser.h"
#include "app/library/data-refresh.h"
#include "shared/controls/pane-host.h"
#include "app/playback/playback-panel.h"
#include "app/library/result-summary.h"
#include "app/library/summary-bar.h"
#include "app/playback/artwork.h"
#include "app/library/connections.h"
#include "resources/resources.h"
#include "app/settings/localization.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <algorithm>
#include <atlgdi.h>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace api = musik::core::api;

// The frame routes Win32 messages and coordinates the lifetime of its panes.
// Each group of handlers is implemented beside the feature it connects.
class MainWindow : public CWindowImpl<MainWindow> {
public:
    static constexpr wchar_t FrameClass[] = L"MusikcubeWtl";
    DECLARE_WND_CLASS_EX(FrameClass, CS_DBLCLKS, -1)
    enum {
        Search = 100,
        Tracks,
        Sidebar,
        Previous,
        PlayPause,
        Stop,
        Next,
        Folders,
        Scan,
        CancelScan,
        Shuffle,
        Repeat,
        Mute,
        Position,
        Volume,
        Artists,
        Albums,
        Sources,
        Genres,
        FloatingMoving = WM_APP + 60,
        FloatingMoved,
        FloatingClose,

        Wake = WM_APP + 1,
        LoadVisible,
        LoadCategoryPages,
        ApplyCategorySelection,
        CloseLibraryTab
    };

    // clang-format off
    BEGIN_MSG_MAP(MainWindow)
        MESSAGE_HANDLER(WM_CREATE, OnCreate)
        MESSAGE_HANDLER(WM_COPYDATA, OnLaunch)
        MESSAGE_HANDLER(taskbarCreated, OnTaskbarCreated)
        MESSAGE_HANDLER(WM_DWMSENDICONICTHUMBNAIL, OnThumbnail)
        MESSAGE_HANDLER(CloseLibraryTab, OnCloseLibraryTab)
        COMMAND_ID_HANDLER(IDC_CONNECTIONS, OnCollection)
        COMMAND_ID_HANDLER(IDC_RECONNECT, OnCollection)
        COMMAND_ID_HANDLER(IDC_EDIT_CONNECTION, OnCollection)
        COMMAND_ID_HANDLER(IDM_CLOSE_CONNECTION, OnCollection)
        MESSAGE_HANDLER(ApplyCategorySelection, OnApplyCategorySelection)
        MESSAGE_HANDLER(FloatingMoving, OnFloatingMove)
        MESSAGE_HANDLER(FloatingMoved, OnFloatingMoveEnd)
        MESSAGE_HANDLER(FloatingClose, OnFloatingClose)
        COMMAND_ID_HANDLER(IDM_ACTIVITY_LOG, OnLog)
        COMMAND_ID_HANDLER(IDM_TRAY_TOGGLE, OnTray)
        COMMAND_ID_HANDLER(IDM_TRAY_RESTORE, OnTray)
        COMMAND_ID_HANDLER(IDM_TRAY_DISMISS, OnTray)
        COMMAND_ID_HANDLER(IDM_TRAY_REFRESH, OnTray)
        COMMAND_ID_HANDLER(IDM_EXIT, OnTray)
        MESSAGE_HANDLER(WM_SHOWWINDOW, OnVisibility)
        MESSAGE_HANDLER(WM_ENDSESSION, OnEndSession)
        COMMAND_RANGE_HANDLER(IDM_LANGUAGE_FIRST, IDM_LANGUAGE_LAST, OnLanguage)
        MESSAGE_HANDLER(WM_GETMINMAXINFO, OnMinimum)
        MESSAGE_HANDLER(WM_DPICHANGED, OnDpi)
        MESSAGE_HANDLER(WM_SETTINGCHANGE, OnTheme)
        MESSAGE_HANDLER(WM_THEMECHANGED, OnTheme)
        MESSAGE_HANDLER(WM_SIZE, OnSize)
        MESSAGE_HANDLER(WM_LBUTTONDOWN, OnBarDrag)
        MESSAGE_HANDLER(WM_MOUSEMOVE, OnMove)
        MESSAGE_HANDLER(WM_LBUTTONUP, OnRelease)
        MESSAGE_HANDLER(WM_CAPTURECHANGED, OnLostCapture)
        NOTIFY_HANDLER(Genres, LVN_BEGINDRAG, OnCategoryDrag)
        NOTIFY_HANDLER(Genres, NM_DBLCLK, OnCategoryActivate)
        NOTIFY_HANDLER(Artists, LVN_BEGINDRAG, OnCategoryDrag)
        NOTIFY_HANDLER(Artists, NM_DBLCLK, OnCategoryActivate)
        NOTIFY_HANDLER(Albums, LVN_BEGINDRAG, OnCategoryDrag)
        NOTIFY_HANDLER(Albums, NM_DBLCLK, OnCategoryActivate)
        NOTIFY_HANDLER(Tracks, LVN_BEGINDRAG, OnTrackDrag)
        MESSAGE_HANDLER(WM_CLOSE, OnClose)
        MESSAGE_HANDLER(WM_DESTROY, OnDestroy)
        MESSAGE_HANDLER(WM_TIMER, OnTimer)
        MESSAGE_HANDLER(WM_HSCROLL, OnScroll)
        MESSAGE_HANDLER(WM_VSCROLL, OnScroll)
        MESSAGE_HANDLER(WM_CONTEXTMENU, OnContextMenu)
        MESSAGE_HANDLER(WM_DRAWITEM, OnDrawItem)
        MESSAGE_HANDLER(WM_MEASUREITEM, OnMeasureItem)
        MESSAGE_HANDLER(WM_MENUCHAR, OnMenuChar)
        MESSAGE_HANDLER(WM_CTLCOLORLISTBOX, OnStaticColor)
        MESSAGE_HANDLER(WM_CTLCOLORSTATIC, OnStaticColor)
        MESSAGE_HANDLER(Artwork::Ready, OnCoverReady)
        MESSAGE_HANDLER(Wake, OnWake)
        MESSAGE_HANDLER(LoadVisible, OnLoadVisible)
        MESSAGE_HANDLER(LoadCategoryPages, OnLoadCategoryPages)
        NOTIFY_HANDLER(IDC_LIBRARY_CHOICE, TCN_SELCHANGE, OnLibraryChoice)
        COMMAND_HANDLER(Search, EN_CHANGE, OnSearchChanged)
        COMMAND_HANDLER(Sidebar, LBN_SELCHANGE, OnSidebar)
        COMMAND_RANGE_HANDLER(IDM_LOCAL_LIBRARY, IDM_REMOTE_LIBRARY, OnCollection)
        COMMAND_RANGE_HANDLER(IDC_SETTINGS, IDC_VISUALIZERS, OnTools)
        COMMAND_ID_HANDLER(IDM_PLUGINS, OnSettings)
        COMMAND_RANGE_HANDLER(IDM_TOGGLE_GENRES, IDM_TOGGLE_SEARCH, OnView)
        COMMAND_RANGE_HANDLER(IDM_VIEW_GENRES, IDM_VIEW_ALBUMS, OnPaneView)
        COMMAND_RANGE_HANDLER(IDM_DOCK_SOURCES, IDM_DOCK_PLAYBACK, OnDockCommand)
        COMMAND_ID_HANDLER(IDM_DOCK_TABS, OnDockCommand)
        COMMAND_ID_HANDLER(IDM_RESET_LAYOUT, OnResetLayout)
        COMMAND_ID_HANDLER(IDM_APPEARANCE, OnAppearance)
        COMMAND_ID_HANDLER(IDM_AUDIO_SETTINGS, OnSettings)
        COMMAND_ID_HANDLER(IDM_ADVANCED_SETTINGS, OnSettings)
        COMMAND_ID_HANDLER(IDM_SERVER_SETTINGS, OnSettings)
        COMMAND_RANGE_HANDLER(IDM_CREATE_PLAYLIST, IDM_COPY_PLAYLIST, OnPlaylistCommand)
        COMMAND_ID_HANDLER(Previous, OnPrevious)
        COMMAND_ID_HANDLER(PlayPause, OnPlayPause)
        COMMAND_ID_HANDLER(Stop, OnStop)
        COMMAND_ID_HANDLER(Next, OnNext)
        COMMAND_ID_HANDLER(Folders, OnFolders)
        COMMAND_ID_HANDLER(Scan, OnScan)
        COMMAND_ID_HANDLER(CancelScan, OnCancelScan)
        COMMAND_ID_HANDLER(Shuffle, OnShuffle)
        COMMAND_ID_HANDLER(Repeat, OnRepeat)
        COMMAND_ID_HANDLER(Mute, OnMute)
        NOTIFY_HANDLER(Position, NM_CUSTOMDRAW, OnTransportDraw)
        NOTIFY_HANDLER(Volume, NM_CUSTOMDRAW, OnTransportDraw)
        NOTIFY_HANDLER(Tracks, NM_CLICK, OnTrackClick)
        NOTIFY_HANDLER(Tracks, NM_DBLCLK, OnActivate)
        NOTIFY_HANDLER(Artists, LVN_ODSTATECHANGED, OnCategoryChanged)
        NOTIFY_HANDLER(Genres, LVN_ODSTATECHANGED, OnCategoryChanged)
        NOTIFY_HANDLER(Albums, LVN_ODSTATECHANGED, OnCategoryChanged)
        NOTIFY_HANDLER(Tracks, LVN_KEYDOWN, OnKeyDown)
        NOTIFY_HANDLER(Tracks, LVN_COLUMNCLICK, OnColumnClick)
        NOTIFY_HANDLER(Artists, NM_CLICK, OnCategoryClick)
        NOTIFY_HANDLER(Genres, NM_CLICK, OnCategoryClick)
        NOTIFY_HANDLER(Albums, NM_CLICK, OnCategoryClick)
        NOTIFY_HANDLER(Artists, LVN_ITEMCHANGED, OnCategoryChanged)
        NOTIFY_HANDLER(Albums, LVN_ITEMCHANGED, OnCategoryChanged)
        NOTIFY_HANDLER(Genres, LVN_ITEMCHANGED, OnCategoryChanged)
        NOTIFY_ID_HANDLER(Tracks, OnListNotify)
        NOTIFY_ID_HANDLER(Artists, OnListNotify)
        NOTIFY_ID_HANDLER(Albums, OnListNotify)
        NOTIFY_ID_HANDLER(Genres, OnListNotify)
    END_MSG_MAP()
    // clang-format on

    void Show(int command) { frame.Show(command); }
    bool TranslateMini(MSG& msg) { return this->mini.Translate(msg); }
    void Zoom(int delta);
    bool CancelDrag();
    void RestoreLibrarySelection(const std::wstring& remoteHost, bool indexer);
    void RevealPlayingTrack();
    void CancelStartupReveal();
    bool SelectAll(HWND target);

private:
    class LibraryListModel;
    class TrackListModel;
    class CategoryListModel;

    struct DropTarget {
        int sidebarRow = -1;
        int trackRow = -1;
        bool after = false;
    };

    static constexpr DWORD ToolbarStyle = WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_ICON | BS_OWNERDRAW;
    static constexpr int RatingSlotWidth = 14;
    static constexpr UINT SearchTimer = 1;
    static constexpr UINT SummaryRetryTimer = 4;
    static constexpr UINT CategoryRetryTimer = 7;

    static constexpr UINT SearchDebounceMs = 300;
    static constexpr UINT CategoryRetryMs = 250;
    static constexpr UINT SummaryRetryMs = 250;

    // Lifecycle and dispatch
    void ApplyCaptionTheme();
    LRESULT OnCreate(UINT, WPARAM, LPARAM, BOOL&);
    void CreateToolbar();
    void CreateLibraryControls();
    void CreatePlayerControls();
    void AttachDockHeading(HWND heading);
    void ListenForUpdates();
    void OnScan(LibraryId id, const mc_indexer_event& event);
    std::wstring ScanActivity(LibraryId id) const;
    LRESULT OnMinimum(UINT, WPARAM, LPARAM l, BOOL&);
    LRESULT OnClose(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnLaunch(UINT, WPARAM, LPARAM, BOOL&);
    void RestorePlayer();
    LRESULT OnTray(WORD, WORD id, HWND, BOOL&);
    inline static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarButtonCreated");
    LRESULT OnTaskbarCreated(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnThumbnail(UINT, WPARAM, LPARAM, BOOL&);
    void UpdateTaskbar(bool install = false);
    CComPtr<ITaskbarList3> taskbar;
    enum class Thumbnail { Idle, Ready, Waiting };
    Thumbnail thumbnail = Thumbnail::Idle;
    void SyncMeters(bool showing = true);
    LRESULT OnVisibility(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnEndSession(UINT, WPARAM, LPARAM, BOOL&);
    static INT_PTR CALLBACK AppearanceProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT OnDestroy(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnWake(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnTimer(UINT, WPARAM id, LPARAM, BOOL&);
    void Report(mc_result result);

    // Appearance and owner drawing
    void ApplyTheme();
    LRESULT OnTheme(UINT, WPARAM, LPARAM, BOOL& handled);
    LRESULT OnAppearance(WORD, WORD id, HWND, BOOL&);
    int Scale(int v) const;
    HFONT FontFor(HWND control, bool bold = false);
    void SetFonts();
    void MeasureTrackColumns();
    void SetWindowIcons();
    LRESULT OnDpi(UINT, WPARAM, LPARAM l, BOOL&);
    int TabPaneEdge() const;
    LRESULT OnMenuChar(UINT, WPARAM key, LPARAM menu, BOOL& handled);
    LRESULT OnMeasureItem(UINT, WPARAM id, LPARAM value, BOOL& handled);
    LRESULT OnDrawItem(UINT, WPARAM id, LPARAM value, BOOL& handled);
    LRESULT OnStaticColor(UINT, WPARAM dc, LPARAM control, BOOL&);

    // Sizing
    LRESULT OnSize(UINT, WPARAM, LPARAM value, BOOL&);
    void ArrangeChildren();
    void ArrangeToolbar(wtl::ChildLayout& layout);
    LRESULT OnBarDrag(UINT, WPARAM, LPARAM l, BOOL&);
    void Relayout();

    // Track and playlist drag operations
    DropTarget FindDropTarget(POINT point);
    void ShowDropTarget(DropTarget target);
    PlaylistSelection CollectSelection(int anchor) const;
    bool CanQueueSelection() const;
    void QueueSelection(const PlaylistSelection& selection, mc_playback_track_action action);
    void QueuePlaylist(int64_t playlist);
    void RemoveSelectedRows(int anchor);
    bool CategoryDropCompatible(const api::PlaylistEntry& target) const;
    bool PrepareCategoryAction(LPNMHDR header, int row);
    void QueryCategoryTracks(std::function<void(api::TrackList)> complete);
    void AppendCategoryTracks(const api::PlaylistEntry& playlist);
    LRESULT OnCategoryDrag(int, LPNMHDR header, BOOL&);
    LRESULT OnCategoryActivate(int, LPNMHDR header, BOOL&);
    LRESULT OnTrackDrag(int, LPNMHDR header, BOOL&);
    void RemovePlaylistRows(int anchor);
    void MovePlaylistRows(const std::vector<size_t>& rows, size_t destination);
    void MoveRow(int from, int to);
    void AppendSelection(const PlaylistSelection& selection, const api::PlaylistEntry& playlist);

    // Mouse capture and drag gestures
    LRESULT OnMove(UINT, WPARAM, LPARAM l, BOOL&);
    LRESULT OnLostCapture(UINT, WPARAM, LPARAM, BOOL&);
    LRESULT OnRelease(UINT, WPARAM, LPARAM l, BOOL&);

    // Pane lifetime
    std::vector<HWND> PaneChildren(int index);
    static DockItem PaneItem(int index);
    void UnhostPane(int index);
    void DockFloating(int index);
    static const wchar_t* PaneTitle(int index);
    SIZE DockPaneSize(int index);
    void FloatPane(int index, POINT point);
    LRESULT OnFloatingMove(UINT, WPARAM index, LPARAM l, BOOL&);
    LRESULT OnFloatingMoveEnd(UINT, WPARAM index, LPARAM, BOOL&);
    LRESULT OnPaneView(WORD, WORD id, HWND, BOOL&);
    LRESULT OnResetLayout(WORD, WORD, HWND, BOOL&);
    void HidePane(int pane);
    LRESULT OnDockCommand(WORD, WORD id, HWND, BOOL&);
    void CommitDocking();
    void SaveDocking();
    LRESULT OnFloatingClose(UINT, WPARAM index, LPARAM, BOOL&);

    // Sidebar input
    bool ResetTrackSearch();
    void ClearSearch();
    LRESULT OnSearchChanged(WORD, WORD, HWND, BOOL&);
    int SidebarRowAt(POINT point);
    void ChangeSidebarHighlight(int& current, int next);
    static LRESULT CALLBACK SidebarInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    void BeginSearch();
    void ApplySearch();
    void PositionSearch();
    RECT InlineEditBounds(int index, RECT row) const;
    static LRESULT CALLBACK SearchInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    void LayoutBrowse();
    void RebuildSidebar(int toggledRow = -1);
    LRESULT OnSidebar(WORD, WORD, HWND, BOOL&);
    enum class SidebarIntent { Select, KeepSearch, ToggleSource };
    LRESULT SelectSidebar(SidebarIntent intent = SidebarIntent::Select, int64_t revealTrack = 0);

    // Local and remote libraries
    void SyncLibraryTabs();
    void SelectLibraryTab(int index);
    void ShowLibraryTabMenu(LibraryId id);
    void MoveLibraryTab(int from, int to);
    void EnableLibraryControls(bool enabled);
    void ShowAddLibraryMenu();
    /* no selection starts a new draft in the corresponding editor. */
    void ShowLocalLibraries(std::optional<LibraryId> selected);
    void ShowConnections(std::optional<LibraryId> selected);
    void ConnectionError(LibraryId id, const std::wstring& message);
    LRESULT OnLibraryChoice(int, LPNMHDR, BOOL&);
    LRESULT OnCollection(WORD, WORD command, HWND, BOOL&);
    LRESULT OnCloseLibraryTab(UINT, WPARAM id, LPARAM, BOOL&);
    void SaveLibraryView();
    void RestoreLibraryView();
    void LoadCollection();

    // Menus and commands
    LRESULT OnLog(WORD, WORD, HWND, BOOL&);
    LRESULT OnView(WORD, WORD id, HWND, BOOL&);
    void AppendLayoutMenu(HMENU menu) const;
    void AppendLanguageMenu(HMENU menu);
    LRESULT OnTools(WORD, WORD id, HWND, BOOL&);
    LRESULT OnLanguage(WORD, WORD id, HWND, BOOL&);
    LRESULT OnSettings(WORD, WORD id, HWND, BOOL&);
    LRESULT OnScan(WORD, WORD, HWND, BOOL&);
    LRESULT OnCancelScan(WORD, WORD, HWND, BOOL&);
    LRESULT OnContextMenu(UINT, WPARAM control, LPARAM coordinates, BOOL&);
    void ShowSidebarMenu(POINT point, bool keyboard);
    void ShowTrackMenu(POINT point, bool keyboard);
    LRESULT OnFolders(WORD, WORD, HWND, BOOL&);

    // Playlist editing
    void PlaylistRowsWritten(mc_result result, unsigned ticket, int64_t playlist);
    api::PlaylistWriteCompletion PlaylistEditCompletion(mc_playlist_event_type type, api::PlaylistEntry edit);
    void OpenSavedPlaylist(int64_t id, std::optional<int32_t> source);
    void EditSmartPlaylist(int64_t id, std::optional<int32_t> source);
    void CopyPlaylist(int64_t id);
    void AddPlaylistMenu(HMENU menu) const;
    LRESULT OnPlaylistCommand(WORD, WORD command, HWND, BOOL&);
    LRESULT PlaylistCommand(WORD command, int64_t target, int row);
    void PositionPlaylistEditor();
    static LRESULT CALLBACK PlaylistEditInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    void BeginPlaylistEdit(int row, int64_t target, std::optional<int32_t> source);
    void FinishPlaylistEdit(bool accept);

    // Dock targeting and headings
    void BeginPaneDrag(int index, POINT point);
    wtl::Docking::Preview PanePreview(int index);
    void DockTabsAtBottom(bool bottom);
    static LRESULT CALLBACK CategoryDockInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    static LRESULT CALLBACK PlaybackDockInput(HWND hwnd, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);

    // Playback and artwork
    LRESULT OnPrevious(WORD, WORD, HWND, BOOL&);
    LRESULT OnPlayPause(WORD, WORD, HWND, BOOL&);
    LRESULT OnStop(WORD, WORD, HWND, BOOL&);
    LRESULT OnNext(WORD, WORD, HWND, BOOL&);
    LRESULT OnShuffle(WORD, WORD, HWND, BOOL&);
    LRESULT OnRepeat(WORD, WORD, HWND, BOOL&);
    LRESULT OnMute(WORD, WORD, HWND, BOOL&);
    LRESULT OnTransportDraw(int, LPNMHDR header, BOOL&);
    LRESULT OnScroll(UINT, WPARAM event, LPARAM control, BOOL&);
    void UpdatePlaybackClock();
    LRESULT OnCoverReady(UINT, WPARAM, LPARAM, BOOL&);
    void ReadCover();
    void UpdatePlayback();
    void ControlPlayback(mc_playback_command command);
    void PlaySelection();
    void PlayRow(int row);

    // Virtual lists
    bool IsActiveTrack(int row) const;
    bool IsUnavailable(int row, const std::optional<musik::core::api::Track>& track) const;
    static void InsetCell(RECT& cell, const wtl::DisplayScale& scale);
    LRESULT OnListNotify(int, LPNMHDR header, BOOL& handled);
    void RequestCategoryPages();
    LRESULT OnLoadCategoryPages(UINT, WPARAM, LPARAM, BOOL&);
    void RequestVisible();
    LRESULT OnLoadVisible(UINT, WPARAM, LPARAM, BOOL&);
    int RatingSlotPixels(int available) const;
    LRESULT OnTrackClick(int, LPNMHDR header, BOOL&);
    LRESULT OnActivate(int, LPNMHDR header, BOOL&);
    LRESULT OnKeyDown(int, LPNMHDR header, BOOL&);
    LRESULT OnColumnClick(int, LPNMHDR header, BOOL&);
    static CategoryField CategoryFor(UINT_PTR controlId);

    // Category selection
    void QueueCategorySelection(CategoryField field, int row);
    static LRESULT CALLBACK CategoryTyping(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data);
    LRESULT OnCategoryClick(int, LPNMHDR header, BOOL&);
    LRESULT OnCategoryChanged(int, LPNMHDR header, BOOL&);
    LRESULT OnApplyCategorySelection(UINT, WPARAM value, LPARAM, BOOL&);
    void ResolveCategoryFilters(bool invalidate = false);
    void RefreshCategories(bool selectionUpdate = false, int64_t revealTrack = 0);

    // Asynchronous library results
    enum class TrackRefresh { Normal, ScanProgress };
    void ApplyDataRefresh();
    void RefreshFilters(bool selectionUpdate = false);
    void RefreshTracks(int64_t revealTrack = 0, TrackRefresh reason = TrackRefresh::Normal);
    void RefreshPlaylists();
    void OpenSelectedPlaylist();
    void ReloadRows(QueueRefresh queue = QueueRefresh::Reload);
    void RefreshQueue(QueueRefresh reason = QueueRefresh::Update);
    void ClearDisplayedResult();
    bool ShowingAllTracks() const;
    void ResetSummary();
    void ReadSummaryPage();
    void FinishSourceRefresh(int64_t revealTrack = 0);
    void SetResult(api::TrackList found, int64_t revealTrack = 0);
    void SortResult(int64_t revealTrack);
    void RevealStartupTrack();
    bool RevealTrackRow(int64_t id);
    void SelectCurrentQueueRow();
    void RestorePlaylistSelection();
    void InstallResult(api::TrackList found);

    // Keep the context alive until the views and outstanding requests are released.
    PlayerSession session;
    Navigation navigation;
    DockController dock;
    FrameLayout frameLayout;
    wtl::DockSplitters<DockTree> splitters { this->frameLayout.tree, this->dock.drag };
    wtl::Frame frame;
    PlayerTray tray;
    wtl::WindowZoom windowZoom;
    wtl::PaneHost sourcePane;
    PlaybackPanel transport;
    MiniPlayer mini;
    TrackList trackList;
    CategoryBrowser categories;
    ResultSummary summary;
    DataRefresh pendingRefresh;

    // Only inactive tabs need a saved view. The displayed controls own the
    // active view until the next tab switch or disconnect.
    struct LibraryView {
        std::string uuid;
        decltype(Navigation::sourceEntries) sources;
        decltype(Navigation::playlists) playlists;
        CategoryBrowser::View categories;
        TrackList::View tracks;
        std::wstring search;
        Navigation::SearchOrigin searchOrigin;
        int64_t playlist = 0;
        bool playlistInCombinedList = false;
    };

    std::unordered_map<LibraryId, LibraryView> savedViews;
    std::unique_ptr<Connections> connections;
    std::vector<LibraryId> libraryTabs;
    bool editingConnections = false;
    std::unordered_map<LibraryId, std::wstring> connectionErrors;
    unsigned collectionTicket = 0;
    std::optional<api::PlayQueue> visibleQueue;
    std::unique_ptr<api::TrackListWindow> previousAllTracks;
    QueueRemoval queueRemoval;
    bool writePending = false;
    std::array<std::optional<int>, 3> categorySelectionChanges;
    bool closing = false;
    std::optional<api::Library> library;
    std::string libraryUuid;

    bool categoryTrackDrag = false;
    int64_t draggedPlaylist = 0;
    std::optional<std::vector<int64_t>> pendingPlaylistSelection;
    int64_t pendingSelectionPlaylist = 0;
    PlaylistSelection dragSelection;
    std::vector<size_t> draggedPlaylistRows;
    int dragRow = -1;
    size_t dragVersion = 0;
    int dropTrackRow = -1;
    bool dropAfter = false;

    bool visibleQueued = false;
    bool categoryPagesQueued = false;
    bool showGenres = true;
    // Controls borrow these handles until they are destroyed or reparented.
    std::map<std::pair<int, bool>, WTL::CFont> fonts;
    HFONT boldFont = nullptr;

    Artwork cover;
    CStatic coverView;
    size_t playlistTicket = 0;
    wtl::TabStrip tabs;
    CButton settingsButton, eqButton, visualsButton, connectionsButton;
    std::vector<std::string> availableLocales;
    CTabCtrl libraryChoice;
    CButton scan, cancelScan;
    CStatic status;
    CButton reconnect;
    CButton editConnection;
    ConnectionMessage connectionMessage;
    CStatic equalizerHeading;
    HWND equalizer = nullptr;

    bool selectCurrentQueueRow = false;
    bool revealStartupTrack = true, trackResultReady = false;
    bool pendingSourceRefresh = false;
    bool searchRefreshPending = false;
};
