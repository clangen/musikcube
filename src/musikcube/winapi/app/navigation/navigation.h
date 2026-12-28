#pragma once
#include "shared/wtl-controls.h"
#include "shared/controls/sidebar.h"
#include "app/settings/server.h"
#include <musikcore/musikcore.hpp>
#include <optional>
#include <vector>
#include <unordered_map>
#include <unordered_set>

struct SidebarRow {
    int source = -1;
    int playlistIndex = -1;
    bool heading = false;
    bool nested = false;
    int64_t playlistId = 0;
    wtl::SidebarChevron chevron = wtl::SidebarChevron::None;
};

// Sidebar positions change as sources and playlists arrive. Keep the selected
// IDs here so a row can be resolved against the current library snapshot.
class Navigation {
public:
    static constexpr int NowPlayingRow = 2;
    static constexpr int SearchRow = 3;
    bool IsSidebarHeading(int row) const;
    wtl::SidebarMetrics RowMetrics(int row, int iconSize) const;
    int PlaylistIndex(int row) const;
    int PlaylistRow(int64_t id, bool combined) const;
    wtl::SidebarActions ActionsForRow(int row) const;
    bool CanAddPlaylist(int row) const;
    bool CanEditSmartPlaylists() const;
    bool CanEditPlaylistRows() const;
    const musik::core::api::PlaylistEntry* FindPlaylist(int64_t id) const;
    int ActiveRow() const;
    int SearchReturnRow() const;
    bool BrowseVisible() const;
    std::wstring SearchText() const;
    void Rebuild(int toggledRow = -1);
    static void ApplyPlaylistEdit(std::vector<musik::core::api::PlaylistEntry>& entries, mc_playlist_event_type type,
        const musik::core::api::PlaylistEntry& edit);
    void UpdatePlaylists(std::vector<musik::core::api::PlaylistEntry> entries, std::optional<int32_t> source);

    std::optional<int32_t> SelectedSource() const;
    std::optional<int32_t> SourceAt(int row) const;
    int SourceRow(int32_t source) const;
    void ToggleSource(int row);
    void ExpandSource(int32_t source) { expandedSources[sourceOwner].insert(source); }
    void SelectSource(std::optional<int32_t> source);

    void Browse(ServerId id) { sourceOwner = id; }
    void RememberTabView();
    void RestoreTabView(int64_t playlist, bool combined = false);
    ServerId BrowsedLibrary() const { return sourceOwner; }
    bool BrowsingRemote() const { return sourceOwner != LocalLibrary; }
    void ForgetSource(ServerId id) {
        selectedSources.erase(id);
        expandedSources.erase(id);
    }

    bool writable = false;
    bool smartPlaylists = false;
    bool showQueue = false;
    int64_t selectedPlaylist = 0;
    bool playlistInCombinedList = false;
    std::vector<musik::core::api::PlaylistEntry> playlists;
    std::vector<std::pair<int32_t, std::wstring>> sourceEntries;
    std::vector<SidebarRow> sidebarRows;
    int globalPlaylistRow = -1;

    CEdit search;
    CListBox sidebar;
    HWND sidebarTips = nullptr;
    std::wstring sidebarTip;
    int dropPlaylistRow = -1;
    int hoverSidebarRow = -1, hoverChevronRow = -1, hoverActionRow = -1, pressedActionRow = -1;
    HWND playlistEditor = nullptr;
    bool editingSearch = false;
    // The filter outlives the editor. Keep the playlist ID because sidebar rows can move.
    struct SearchOrigin {
        bool queue = false;
        int64_t playlist = 0;
        bool combined = false;
    };
    SearchOrigin searchOrigin;
    int playlistEditRow = -1;
    int64_t playlistEditTarget = 0;
    std::optional<int32_t> playlistEditSource;

private:
    enum class TabView { AllTracks, NowPlaying, LibrarySpecific };
    TabView tabView = TabView::AllTracks;

    // Source IDs are scoped to a library. Two servers can both have source 1.
    ServerId sourceOwner = LocalLibrary;
    std::unordered_map<ServerId, int32_t> selectedSources;
    std::unordered_map<ServerId, std::unordered_set<int32_t>> expandedSources;
};
