#include "shared/fixture.h"
#include "app/dialogs/smart-rule-rows.h"
#include "app/library/track-selection.h"
#include "app/navigation/navigation.h"
#include "resources/resources.h"
#include <commctrl.h>
#include <cstdio>
#include <stdexcept>

namespace api = musik::core::api;

namespace {
    void Check(bool ok, const char* description) {
        if (!ok) {
            std::fprintf(stderr, "Failed check: %s\n", description);
            throw std::runtime_error(description);
        }
    }

    void CheckTabView() {
        Navigation navigation;
        navigation.Browse(1);
        navigation.SelectSource(12);
        navigation.selectedPlaylist = 5;
        navigation.RememberTabView();
        navigation.Browse(2);
        navigation.RestoreTabView(9);
        Check(navigation.selectedPlaylist == 9 && !navigation.showQueue, "playlist IDs stay local to each tab");

        navigation.selectedPlaylist = 0;
        navigation.showQueue = true;
        navigation.RememberTabView();
        navigation.Browse(1);
        navigation.RestoreTabView(5);
        Check(navigation.ActiveRow() == Navigation::NowPlayingRow && !navigation.selectedPlaylist,
            "Now Playing overrides the previous playlist");
        Check(navigation.SelectedSource() == 12, "Now Playing leaves the library scope alone");

        navigation.RememberTabView();
        navigation.Browse(2);
        navigation.RestoreTabView(0);
        Check(navigation.showQueue, "Now Playing follows the user to a new tab");

        navigation.showQueue = false;
        navigation.RememberTabView();
        navigation.Browse(1);
        navigation.RestoreTabView(5);
        Check(navigation.ActiveRow() == 1 && !navigation.SelectedSource() && !navigation.selectedPlaylist,
            "All tracks follows the user back to a scoped tab");
    }

    void CheckPlaylistRefresh() {
        Navigation navigation;
        navigation.playlists = { { 1, "Moved", 2, MC_PLAYLIST_SMART }, { 2, "Kept", 2 }, { 3, "Deleted", 0 } };
        navigation.UpdatePlaylists({ { 1, "Moved", 0, MC_PLAYLIST_SMART } }, 0);
        Check(navigation.playlists.size() == 2 && navigation.FindPlaylist(1) &&
                navigation.FindPlaylist(1)->sourceId == 0 && navigation.FindPlaylist(2) && !navigation.FindPlaylist(3),
            "a scoped refresh replaces moved playlists and preserves unrelated sources");

        auto saved = std::move(navigation.playlists);
        Navigation::ApplyPlaylistEdit(saved, MC_PLAYLIST_RENAMED, { 1, "Renamed", {} });
        Navigation::ApplyPlaylistEdit(saved, MC_PLAYLIST_DELETED, { 2, {}, {} });
        Navigation::ApplyPlaylistEdit(saved, MC_PLAYLIST_CREATED, { 4, "Added", 2 });
        Navigation::ApplyPlaylistEdit(saved, MC_PLAYLIST_CREATED, { 4, "Added", 2 });
        Check(saved.size() == 2 && saved[0].name == "Renamed" && saved[0].kind == MC_PLAYLIST_SMART &&
                saved[0].sourceId == 0 && saved[1].id == 4 && saved[1].sourceId == 2,
            "edits to an inactive tab preserve ownership, kind and one copy of each playlist");
    }

    void CheckPlaylistOrder() {
        Navigation navigation;
        navigation.sidebar.Attach(CreateWindowW(L"LISTBOX", L"", WS_POPUP | LBS_HASSTRINGS, 0, 0, 240, 600, nullptr,
            nullptr, GetModuleHandleW(nullptr), nullptr));
        navigation.search.Attach(
            CreateWindowW(L"EDIT", L"", WS_POPUP, 0, 0, 240, 30, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr));
        Check(navigation.sidebar.IsWindow() && navigation.search.IsWindow(), "create sidebar controls");

        navigation.sourceEntries = { { 0, L"Music files" } };
        navigation.playlists = {
            { 1, "Zulu", {} },
            { 2, "Night", 0, MC_PLAYLIST_SMART },
            { 3, "alpha", {} },
            { 4, "Zebra", {}, MC_PLAYLIST_SMART },
            { 5, "Echo", 0 },
            { 6, "bravo", {}, MC_PLAYLIST_SMART },
        };
        navigation.selectedPlaylist = 4;
        auto order = [&] {
            navigation.Rebuild();
            std::vector<int64_t> ids;
            for (const auto& row : navigation.sidebarRows) {
                if (row.playlistId) {
                    ids.push_back(row.playlistId);
                }
            }
            return ids;
        };

        Check(order() == std::vector<int64_t> { 6, 2, 4, 3, 5, 1 }, "smart first, then manual, each alphabetical");
        using Chevron = wtl::SidebarChevron;
        using Action = wtl::SidebarAction;
        const auto actions = [&](int row, Chevron chevron, Action action = Action::None) {
            const auto buttons = navigation.ActionsForRow(row);
            return buttons.chevron == chevron && buttons.action == action;
        };
        Check(actions(5, Chevron::Collapsed) && !navigation.CanAddPlaylist(5),
            "a source with cached playlists discloses them before the first visit");
        navigation.playlists[3].name = "Autumn";
        Check(order() == std::vector<int64_t> { 4, 6, 2, 3, 5, 1 }, "renamed playlist moves within its group");
        Check(navigation.PlaylistIndex(navigation.sidebar.GetCurSel()) == 3, "selection follows the renamed playlist");

        navigation.hoverSidebarRow = 5;
        navigation.selectedPlaylist = 0;
        navigation.SelectSource(0);
        navigation.ToggleSource(5);
        Check(order() == std::vector<int64_t> { 2, 5, 4, 6, 3, 1 }, "source and global sections sort independently");
        Check(navigation.hoverSidebarRow == 5, "inserting source playlists keeps the source hovered");
        Check(actions(5, Chevron::Expanded), "an open read-only source points down");
        navigation.writable = true;
        navigation.selectedPlaylist = 2;
        navigation.Rebuild();
        Check(actions(5, Chevron::Expanded, Action::AddOnHover) && navigation.CanAddPlaylist(5),
            "an expanded source offers add on hover while a playlist has focus");
        Check(navigation.ActiveRow() == 6, "selecting a child keeps its source open");
        navigation.selectedPlaylist = 4;
        Check(order() == std::vector<int64_t> { 2, 5, 4, 6, 3, 1 } && actions(5, Chevron::Expanded, Action::AddOnHover),
            "selecting a global playlist leaves the source open");
        Check(navigation.PlaylistIndex(navigation.sidebar.GetCurSel()) == 3,
            "the global playlist is selected below the open branch");

        navigation.selectedPlaylist = 0;
        navigation.showQueue = true;
        navigation.Rebuild();
        Check(navigation.SelectedSource() == 0 && actions(5, Chevron::Expanded, Action::AddOnHover) &&
                navigation.CanAddPlaylist(5),
            "Now Playing keeps the source open");
        navigation.showQueue = false;
        navigation.Rebuild();
        const int sourceRow = navigation.sidebar.GetCurSel();
        Check(sourceRow == 5 && actions(sourceRow, Chevron::Expanded, Action::AddOnHover),
            "returning to the same source preserves its playlists");
        navigation.search.SetWindowText(L"test");
        navigation.editingSearch = true;
        navigation.Rebuild();
        Check(actions(sourceRow, Chevron::Expanded, Action::AddOnHover) &&
                navigation.sidebar.GetCurSel() == sourceRow && navigation.SearchReturnRow() == -1,
            "editing a scoped search keeps the source selected and expanded");
        Check(navigation.ActionsForRow(Navigation::SearchRow).Empty(), "the editor has no clear button");
        navigation.editingSearch = false;
        navigation.Rebuild();
        Check(navigation.sidebar.GetCurSel() == sourceRow, "searching within a source keeps it selected");

        navigation.SelectSource(std::nullopt);
        Check(order() == std::vector<int64_t> { 2, 5, 4, 6, 2, 3, 5, 1 },
            "All tracks keeps both the open branch and combined list");
        for (int size : { 16, 24, 32 }) {
            const auto parent = navigation.RowMetrics(5, size);
            const auto child = navigation.RowMetrics(6, size);
            const auto combined = navigation.RowMetrics(navigation.globalPlaylistRow + 3, size);
            const int indent = MulDiv(size, 12, 16);
            Check(child.iconLeft == parent.iconLeft + indent && child.textLeft == parent.textLeft + indent &&
                    combined.iconLeft == parent.iconLeft && combined.textLeft == parent.textLeft,
                "only the copy under a source is indented at each scale");
        }
        Check(navigation.sidebar.GetTextLen(6) == 5, "the child label contains just the playlist name");
        navigation.search.SetWindowText(L"");
        navigation.selectedPlaylist = 2;
        navigation.RememberTabView();
        navigation.sidebar.SetCurSel(6);
        navigation.RestoreTabView(2, true);
        navigation.Rebuild();
        Check(navigation.ActiveRow() == navigation.globalPlaylistRow + 3,
            "restoring a tab keeps the combined copy selected regardless of the outgoing tab");
        Check(navigation.PlaylistRow(2, false) == 6 &&
                navigation.PlaylistRow(2, true) == navigation.globalPlaylistRow + 3,
            "rename uses the clicked copy even when the other copy is selected");
        navigation.playlists[1].name = "AAA";
        navigation.searchOrigin = Navigation::SearchOrigin { false, 2, true };
        navigation.Rebuild();
        Check(navigation.sidebar.GetCurSel() == navigation.globalPlaylistRow + 1,
            "renaming a selected duplicate keeps it in the combined list");
        Check(navigation.SearchReturnRow() == navigation.globalPlaylistRow + 1,
            "Escape finds the same copy of a playlist after a rename moves it");
        navigation.searchOrigin = {};
        navigation.playlists[1].name = "Night";
        navigation.selectedPlaylist = 0;
        navigation.search.SetWindowText(L"test");
        navigation.ToggleSource(5);
        Check(
            order() == std::vector<int64_t> { 4, 6, 2, 3, 5, 1 } && actions(5, Chevron::Collapsed, Action::AddOnHover),
            "All tracks restores the combined playlist list");
        navigation.searchOrigin = Navigation::SearchOrigin { true, 0, false };
        navigation.editingSearch = true;
        navigation.Rebuild();
        navigation.Rebuild();
        Check(navigation.sidebar.GetCurSel() == 1 && navigation.SearchReturnRow() == Navigation::NowPlayingRow,
            "a search from Now Playing filters All tracks until Escape");
        navigation.editingSearch = false;
        navigation.Rebuild();
        Check(navigation.sidebar.GetCurSel() == 1 && navigation.SearchReturnRow() == Navigation::NowPlayingRow,
            "accepting the search remembers Now Playing until the filter is cleared");
        Check(actions(Navigation::SearchRow, Chevron::None, Action::Clear) &&
                !navigation.CanAddPlaylist(Navigation::SearchRow),
            "the accepted filter offers clear without playlist actions");
        Check(navigation.sidebar.GetTextLen(Navigation::SearchRow) == 4, "the accepted query has no added prefix");
        navigation.showQueue = true;
        navigation.Rebuild();
        Check(navigation.sidebar.GetCurSel() == Navigation::NowPlayingRow, "a saved query does not override the queue");
        navigation.showQueue = false;
        navigation.search.SetWindowText(L"");
        navigation.Rebuild();
        Check(navigation.sidebar.GetCurSel() == 1, "clearing the search restores All tracks");
        Check(navigation.ActionsForRow(Navigation::SearchRow).Empty(), "the empty prompt has no clear button");

        navigation.sidebar.SetWindowPos(
            HWND_BOTTOM, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        navigation.playlists.clear();
        navigation.writable = true;
        navigation.Rebuild();
        Check(actions(sourceRow, Chevron::None, Action::AddOnHover) && navigation.CanAddPlaylist(sourceRow),
            "an empty source offers add on hover without selecting it first");
        Check(actions(navigation.globalPlaylistRow, Chevron::None, Action::Add),
            "the Playlists heading always shows add");
        navigation.writable = false;
        Check(actions(sourceRow, Chevron::None) && !navigation.CanAddPlaylist(sourceRow),
            "empty read-only sources have no action");
        navigation.writable = true;
        navigation.sourceEntries.emplace_back(2, L"Second");
        navigation.UpdatePlaylists({ { 7, "Child", 2 }, { 8, "Global", {} } }, std::nullopt);
        navigation.SelectSource(0);
        Check(order() == std::vector<int64_t> { 8 }, "hide other sources' cached playlists");
        Check(actions(sourceRow, Chevron::None, Action::AddOnHover),
            "selection does not pin the empty source add button");
        navigation.UpdatePlaylists({ { 9, "Global", {} } }, 0);
        Check(order() == std::vector<int64_t> { 9 } && actions(sourceRow + 1, Chevron::Collapsed, Action::AddOnHover),
            "a scoped refresh keeps the other source cached");
        navigation.SelectSource(2);
        navigation.ToggleSource(6);
        Check(order() == std::vector<int64_t> { 7, 9 }, "expand immediately from the cached snapshot");
        navigation.SelectSource(0);
        navigation.UpdatePlaylists({ { 9, "Global", {} }, { 10, "First", 0 } }, 0);
        navigation.ToggleSource(5);
        Check(order() == std::vector<int64_t> { 10, 7, 9 }, "two sources stay open together");
        Check(navigation.CanAddPlaylist(7) && navigation.SourceAt(7) == 2 &&
                !navigation.SourceAt(navigation.globalPlaylistRow),
            "add targets its own source even when another is selected");
        // Losing focus closes the new-playlist editor before the mouse
        // handler selects the row that was under the pointer.
        navigation.sidebarRows.insert(navigation.sidebarRows.begin() + 6, SidebarRow {});
        const auto clicked = navigation.SourceAt(8);
        navigation.sidebarRows.erase(navigation.sidebarRows.begin() + 6);
        Check(clicked && navigation.SourceRow(*clicked) == 7 && navigation.SourceRow(0) == 5 &&
                navigation.SourceRow(99) == -1,
            "source clicks survive removal of the inline editor");
        navigation.hoverSidebarRow = navigation.hoverChevronRow = 5;
        navigation.pressedActionRow = 7;
        SetCapture(navigation.sidebar);
        navigation.ToggleSource(5);
        navigation.Rebuild(5);
        Check(GetCapture() != navigation.sidebar && navigation.pressedActionRow == -1,
            "a refresh cancels a held add button");
        Check(navigation.hoverChevronRow == 5, "the chevron stays hovered when the branch closes");
        Check(order() == std::vector<int64_t> { 7, 9 } && actions(5, Chevron::Collapsed, Action::AddOnHover) &&
                navigation.CanAddPlaylist(5),
            "a closed writable source still offers add without reopening the branch");
        navigation.Browse(12);
        Check(order() == std::vector<int64_t> { 7, 10, 9 } && actions(6, Chevron::Collapsed, Action::AddOnHover),
            "another tab starts closed");
        navigation.Browse(DefaultLocalLibrary);
        Check(order() == std::vector<int64_t> { 7, 9 }, "each library keeps its own open sources");
        navigation.ToggleSource(6);
        navigation.Rebuild(6);
        ValidateRect(navigation.sidebar, nullptr);
        navigation.UpdatePlaylists({ { 9, "Global", {} } }, std::nullopt);
        navigation.Rebuild();
        Check(actions(sourceRow + 1, Chevron::None, Action::AddOnHover) &&
                GetUpdateRect(navigation.sidebar, nullptr, FALSE),
            "a late deletion clears the chevron even if visible labels are unchanged");

        navigation.ExpandSource(2);
        navigation.UpdatePlaylists({ { 9, "Global", {} }, { 11, "First child", 2 } }, std::nullopt);
        Check(order() == std::vector<int64_t> { 11, 9 } && navigation.SelectedSource() == 0,
            "creating the first playlist reveals it without changing the active source");
        navigation.ToggleSource(5);
        for (int i = 0; i < 60; ++i) {
            navigation.playlists.push_back({ 100 + i, "Source playlist", 0 });
            navigation.playlists.push_back({ 200 + i, "Global playlist", {} });
        }
        navigation.Rebuild();
        navigation.sidebar.SetTopIndex(48);
        Check(navigation.sidebar.GetTopIndex() > 6, "scroll past the source before switching");
        navigation.ToggleSource(5);
        navigation.Rebuild(5);
        Check(navigation.sidebar.GetCurSel() == 5 && navigation.sidebar.GetTopIndex() <= 5,
            "closing a long branch keeps its source in view");
        navigation.search.DestroyWindow();
        navigation.sidebar.DestroyWindow();
    }

    void CheckComboBoxUpdate(HWND dialog) {
        const auto combo = GetDlgItem(dialog, IDC_ORDER);
        {
            wtl::ComboBoxUpdate orders(combo);
            orders.Add(L"Album", MC_TRACK_SEARCH_ALBUM, false);
            orders.Add(L"Title", MC_TRACK_SEARCH_TITLE, true);
        }

        const auto selection = SendMessageW(combo, CB_GETCURSEL, 0, 0);
        Check(selection == 1 && SendMessageW(combo, CB_GETITEMDATA, selection, 0) == MC_TRACK_SEARCH_TITLE,
            "batch retains selected item and sort order");
        Check((GetWindowLongPtrW(combo, GWL_STYLE) & WS_VISIBLE) != 0, "batch restores redraw before parent is shown");

        ShowWindow(combo, SW_HIDE);
        {
            wtl::ComboBoxUpdate orders(combo);
            orders.Add(L"Album", MC_TRACK_SEARCH_ALBUM, true);
        }
        Check(SendMessageW(combo, CB_GETCOUNT, 0, 0) == 1, "rebind replaces stale choices");
        Check(!(GetWindowLongPtrW(combo, GWL_STYLE) & WS_VISIBLE), "batch leaves hidden combo hidden");
        ShowWindow(combo, SW_SHOWNA);
    }

    void CheckScrolling(const api::TrackPredicateQuerySchema& schema) {
        INITCOMMONCONTROLSEX controls { sizeof(controls), ICC_DATE_CLASSES };
        InitCommonControlsEx(&controls);
        auto dialog = CreateDialogW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SMART_PLAYLIST), nullptr, nullptr);
        Check(dialog != nullptr, "create editor");
        CheckComboBoxUpdate(dialog);
        auto viewport = GetDlgItem(dialog, IDC_RULES);
        smart::RuleRows rows;
        rows.Initialize(dialog);
        smart::Draft draft;
        for (int i = 0; i < 11; ++i) {
            draft.Add(draft.root.get(), false, schema);
        }
        rows.Populate(draft, schema);

        // Sending scroll commands alone misses a STATIC control that lets
        // mouse clicks pass through its scrollbar to the parent dialog.
        RECT panel {};
        GetWindowRect(viewport, &panel);
        auto point = MAKELPARAM(panel.right - 2, (panel.bottom + panel.top) / 2);
        Check(SendMessageW(viewport, WM_NCHITTEST, 0, point) == HTVSCROLL, "scrollbar accepts clicks");
        SendMessageW(viewport, WM_VSCROLL, SB_BOTTOM, 0);
        Check(GetScrollPos(viewport, SB_VERT) > 0, "scroll through rule rows");
        Check(!GetWindow(viewport, GW_CHILD), "inactive rules allocate no child windows");

        auto click = [&](int x, int y) {
            RECT units { 0, 0, x, y };
            MapDialogRect(dialog, &units);
            auto point = MAKELPARAM(units.right, units.bottom);
            SendMessageW(viewport, WM_LBUTTONDOWN, MK_LBUTTON, point);
            SendMessageW(viewport, WM_LBUTTONUP, 0, point);
        };

        // The header remains interactive after scrolling. An added rule
        // should be revealed in the last slot and the text editor reused.
        click(12, 10);
        Check(draft.root->negations == 1, "Not precedes the outer group");
        click(175, 10);
        Check(draft.root->children.size() == 12, "outer group remains pinned");
        constexpr int valueColumn = 320;
        click(valueColumn, 150);
        auto input = GetDlgItem(viewport, IDC_VALUE);
        Check(input != nullptr, "activate value in scrolled row");
        SetWindowTextW(input, L"last");
        Check(draft.root->children.back()->value == "last", "update the visible rule");
        SendMessageW(viewport, WM_VSCROLL, SB_TOP, 0);
        click(valueColumn, 30);
        Check(GetDlgItem(viewport, IDC_VALUE) == input, "reuse value input");
        SetWindowTextW(input, L"first");
        Check(draft.root->children.front()->value == "first" && draft.root->children.back()->value == "last",
            "scrolling keeps values in their own rows");

        // Tab past Remove to the next row's leading Not checkbox.
        SendMessageW(input, WM_KEYDOWN, VK_TAB, 0);
        SendMessageW(viewport, WM_KEYDOWN, VK_TAB, 0);
        SendMessageW(viewport, WM_KEYDOWN, VK_SPACE, 0);
        Check(draft.root->children[1]->negations == 1, "tab to Not");
        SendMessageW(viewport, WM_KEYDOWN, VK_UP, 0);
        SendMessageW(viewport, WM_KEYDOWN, VK_SPACE, 0);
        Check(draft.root->children.front()->negations == 1, "move up in the same column");
        click(valueColumn, 50);
        SetWindowTextW(input, L"second");
        SendMessageW(input, WM_KEYDOWN, VK_ESCAPE, 0);
        Check(draft.root->children[1]->value == "second" && !(GetWindowLongPtrW(input, GWL_STYLE) & WS_VISIBLE),
            "escape leaves the inline editor");

        SendMessageW(viewport, WM_VSCROLL, SB_BOTTOM, 0);

        draft.root->children.resize(1);
        rows.Populate(draft, schema);
        RECT compact {}, save {};
        GetWindowRect(viewport, &compact);
        GetWindowRect(GetDlgItem(dialog, IDOK), &save);
        Check(GetScrollPos(viewport, SB_VERT) == 0 && compact.bottom < panel.bottom && compact.bottom <= save.top,
            "removing rows resets scrolling and clears the footer");
        draft.Load(smart::test::NestedQuery(), schema);
        rows.Populate(draft, schema);
        api::TrackPredicateQuery saved;
        const smart::Rule* invalid = nullptr;
        Check(!draft.Build(schema, saved, invalid) && saved.order == MC_TRACK_SEARCH_TITLE && saved.maxTracks == 5 &&
                saved.predicate.children.front().children.front().field == "tag:MissingKey" &&
                saved.predicate.children[1].op == MC_PRED_ANY && saved.predicate.children.back().number == 2000000001,
            "AppKit and WTL display the same playlist without losing nested rules");
        DestroyWindow(dialog);
    }
}

int main() {
    CheckTabView();
    CheckPlaylistRefresh();
    CheckPlaylistOrder();
    CheckScrolling(smart::test::Schema());

    PlaylistSelection selection { { 1 }, "0" };
    api::PlaylistEntry entry { 1, "Example", 0 };
    Check(selection.Accepts(entry), "ordinary playlist accepts matching source");
    entry.sourceId = 1;
    Check(!selection.Accepts(entry), "playlist targets follow the selected tracks' source");
    entry.sourceId = 0;
    entry.kind = MC_PLAYLIST_SMART;
    Check(!selection.Accepts(entry), "computed playlist rejects manual drops");
}
