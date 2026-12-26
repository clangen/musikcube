#include "navigation.h"
#include "shared/text/encoding.h"
#include "app/settings/localization.h"
#include <algorithm>
#include <shlwapi.h>

bool Navigation::IsSidebarHeading(int row) const {
    return row >= 0 && size_t(row) < sidebarRows.size() && sidebarRows[row].heading;
}

wtl::SidebarMetrics Navigation::RowMetrics(int row, int iconSize) const {
    const bool nested = row >= 0 && size_t(row) < sidebarRows.size() && sidebarRows[row].nested;
    return wtl::SidebarMetrics(iconSize, nested);
}

int Navigation::PlaylistIndex(int row) const {
    if (row < 0 || size_t(row) >= sidebarRows.size() || !sidebarRows[row].playlistId) {
        return -1;
    }

    // A refresh can replace the entries while the inline editor holds the
    // old rows in place. Use the cached index only while its ID matches.
    const int index = sidebarRows[row].playlistIndex;
    if (index >= 0 && size_t(index) < playlists.size() && playlists[index].id == sidebarRows[row].playlistId) {
        return index;
    }
    auto found = std::find_if(playlists.begin(), playlists.end(), [&](const auto& playlist) {
        return playlist.id == sidebarRows[row].playlistId;
    });

    return found == playlists.end() ? -1 : static_cast<int>(found - playlists.begin());
}

// In All Tracks a playlist can appear both under its source and in the
// combined list. Keep the selection or editor on the copy the user chose.
int Navigation::PlaylistRow(int64_t id, bool combined) const {
    int fallback = -1;
    for (size_t i = 0; i < sidebarRows.size(); ++i) {
        if (sidebarRows[i].playlistId == id) {
            const int row = static_cast<int>(i);
            if ((row > globalPlaylistRow) == combined) {
                return row;
            }
            fallback = row;
        }
    }
    return fallback;
}

wtl::SidebarActions Navigation::ActionsForRow(int row) const {
    if (row < 0 || size_t(row) >= sidebarRows.size()) {
        return {};
    }
    if (row == SearchRow && !editingSearch && search.GetWindowTextLength()) {
        return { wtl::SidebarChevron::None, wtl::SidebarAction::Clear };
    }
    if (row == globalPlaylistRow) {
        return { wtl::SidebarChevron::None, writable ? wtl::SidebarAction::Add : wtl::SidebarAction::None };
    }
    if (!SourceAt(row)) {
        return {};
    }
    return { sidebarRows[row].chevron, writable ? wtl::SidebarAction::AddOnHover : wtl::SidebarAction::None };
}

bool Navigation::CanAddPlaylist(int row) const {
    const auto action = ActionsForRow(row).action;
    return action == wtl::SidebarAction::Add || action == wtl::SidebarAction::AddOnHover;
}

bool Navigation::CanEditSmartPlaylists() const {
    return writable && smartPlaylists;
}

const musik::core::api::PlaylistEntry* Navigation::FindPlaylist(int64_t id) const {
    auto entry = std::find_if(playlists.begin(), playlists.end(), [id](const auto& item) {
        return item.id == id;
    });

    return entry == playlists.end() ? nullptr : &*entry;
}

bool Navigation::CanEditPlaylistRows() const {
    auto entry = FindPlaylist(selectedPlaylist);
    return writable && entry && entry->kind == MC_PLAYLIST_MANUAL;
}

int Navigation::SearchReturnRow() const {
    if (searchOrigin.queue) {
        return NowPlayingRow;
    }
    return searchOrigin.playlist ? PlaylistRow(searchOrigin.playlist, searchOrigin.combined) : -1;
}

int Navigation::ActiveRow() const {
    if (showQueue) {
        return NowPlayingRow;
    }

    if (selectedPlaylist) {
        const int row = PlaylistRow(selectedPlaylist, playlistInCombinedList);
        if (row >= 0) {
            return row;
        }
    }

    if (const auto source = SelectedSource()) {
        if (const int row = SourceRow(*source); row >= 0) {
            return row;
        }
    }

    // Search filters the selected library or source. It has its own focus and fill.
    return 1;
}

std::wstring Navigation::SearchText() const {
    const int length = search.GetWindowTextLength();
    std::wstring text(length + 1, L'\0');
    text.resize(search.GetWindowText(text.data(), length + 1));
    return text;
}

bool Navigation::BrowseVisible() const {
    if (showQueue || selectedPlaylist) {
        return false;
    }

    auto selected = SelectedSource();

    for (auto& entry : sourceEntries) {
        if (selected == entry.first && (entry.second == L"Audio CDs" || entry.second == L"Audio CD")) {
            return false;
        }
    }

    return true;
}

void Navigation::ApplyPlaylistEdit(std::vector<musik::core::api::PlaylistEntry>& entries, mc_playlist_event_type type,
    const musik::core::api::PlaylistEntry& edit) {
    auto found = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) {
        return entry.id == edit.id;
    });
    if (type == MC_PLAYLIST_CREATED && found == entries.end() && edit.id) {
        entries.push_back(edit);
    }
    else if (type == MC_PLAYLIST_DELETED && found != entries.end()) {
        entries.erase(found);
    }
    else if (type == MC_PLAYLIST_RENAMED && found != entries.end()) {
        found->name = edit.name;
    }
}

void Navigation::UpdatePlaylists(std::vector<musik::core::api::PlaylistEntry> entries, std::optional<int32_t> source) {
    // A scoped reply replaces the global playlists and one source. Keep the
    // other sources ready to expand, even after switching away from this tab.
    if (source) {
        // A smart playlist can change owners. The new entry supersedes any
        // cached copy from a different source.
        std::unordered_set<int64_t> refreshed;
        for (const auto& entry : entries) {
            refreshed.insert(entry.id);
        }
        for (auto& entry : playlists) {
            if (entry.sourceId && entry.sourceId != source && !refreshed.count(entry.id)) {
                entries.push_back(std::move(entry));
            }
        }
    }
    playlists = std::move(entries);
}

void Navigation::Rebuild(int toggledRow) {
    if (playlistEditor) {
        return;
    }

    int top = sidebar.GetTopIndex();
    std::vector<SidebarRow> nextRows;
    std::vector<std::wstring> labels;
    auto add = [&](const std::wstring& label, SidebarRow row) {
        if (row.playlistIndex >= 0 && size_t(row.playlistIndex) < playlists.size()) {
            row.playlistId = playlists[row.playlistIndex].id;
        }

        nextRows.push_back(row);
        labels.push_back(label);
    };

    add(Localize(L"library"), { -1, -1, true });
    add(Localize(L"all_tracks"), {});
    add(Localize(L"now_playing"), {});
    const auto searchText = SearchText();
    add(searchText.empty() ? Localize(L"search_prompt") : searchText, {});
    add(Localize(L"browse_by_source"), { -1, -1, true });
    const auto selectedSource = SelectedSource();
    const auto& expanded = expandedSources[sourceOwner];

    // Sort display labels once, keeping the original indices for selection,
    // drag targets and context menus. Cached and freshly loaded rows use
    // the same order, including when a rename moves the selected playlist.
    struct PlaylistLabel {
        int index;
        std::wstring name;
    };
    std::unordered_set<int32_t> withPlaylists;
    std::vector<PlaylistLabel> ordered;
    ordered.reserve(playlists.size());

    for (size_t i = 0; i < playlists.size(); ++i) {
        const auto owner = playlists[i].sourceId;
        if (owner) {
            withPlaylists.insert(*owner);
            if (selectedSource && !expanded.count(*owner)) {
                continue;
            }
        }
        ordered.push_back({ static_cast<int>(i), wtl::Wide(playlists[i].name) });
    }

    std::sort(ordered.begin(), ordered.end(), [&](const PlaylistLabel& a, const PlaylistLabel& b) {
        const auto& left = playlists[a.index];
        const auto& right = playlists[b.index];

        if (left.kind != right.kind) {
            return left.kind == MC_PLAYLIST_SMART;
        }

        const int comparison = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
        return comparison == 0 ? left.id < right.id : comparison < 0;
    });

    for (size_t i = 0; i < sourceEntries.size(); ++i) {
        const auto& sourceLabel = sourceEntries[i].second;
        const wchar_t* sourceKey = sourceLabel == L"Music files" ? L"music_files"
            : sourceLabel == L"Audio CDs"                        ? L"audio_cds"
            : sourceLabel == L"Audio CD"                         ? L"audio_cd"
            : sourceLabel == L"Tracker modules"                  ? L"tracker_modules"
            : sourceLabel == L"Game music"                       ? L"game_music"
                                                                 : nullptr;
        add(sourceKey ? Localize(sourceKey) : sourceLabel, { (int) i, -1, false });

        const auto id = sourceEntries[i].first;
        if (!withPlaylists.count(id)) {
            continue;
        }
        const bool open = expanded.count(id) != 0;
        nextRows.back().chevron = open ? wtl::SidebarChevron::Expanded : wtl::SidebarChevron::Collapsed;
        if (open) {
            for (const auto& item : ordered) {
                if (playlists[item.index].sourceId == id) {
                    add(item.name, { -1, item.index, false, true });
                }
            }
        }
    }

    // Only the clicked branch changes above the Playlists heading. The
    // combined list below it may change at the same time as the filter.
    const int nextHeading = static_cast<int>(nextRows.size());
    add(Localize(L"playlists"), { -1, -1, true });

    for (const auto& item : ordered) {
        if (!selectedSource || !playlists[item.index].sourceId) {
            add(item.name, { -1, item.index, false });
        }
    }

    // Keep unchanged rows in the list box so a partial refresh preserves
    // the scroll position and the current selection.
    auto matches = [&](size_t oldIndex, size_t newIndex) {
        if (oldIndex >= sidebarRows.size() || newIndex >= nextRows.size()) {
            return false;
        }

        const auto& before = sidebarRows[oldIndex];
        const auto& after = nextRows[newIndex];
        int length = sidebar.GetTextLen(static_cast<int>(oldIndex));

        if (length < 0) {
            return false;
        }

        std::wstring text(length + 1, L'\0');
        sidebar.GetText(static_cast<int>(oldIndex), text.data());
        text.resize(length);

        return before.source == after.source && before.playlistId == after.playlistId &&
            before.heading == after.heading && before.nested == after.nested && text == labels[newIndex];
    };

    size_t prefix = 0;

    while (prefix < sidebarRows.size() && prefix < nextRows.size() && matches(prefix, prefix)) {
        ++prefix;
    }

    size_t suffix = 0;

    while (suffix < sidebarRows.size() - prefix && suffix < nextRows.size() - prefix &&
        matches(sidebarRows.size() - suffix - 1, nextRows.size() - suffix - 1))
    {
        ++suffix;
    }

    bool unchanged = prefix == sidebarRows.size() && prefix == nextRows.size();
    /* A failed or partially constructed list must be rebuilt from the actual control state. */
    if (sidebar.GetCount() != static_cast<int>(sidebarRows.size())) {
        prefix = suffix = 0;
        unchanged = false;
    }

    if (unchanged) {
        // Source actions can change even if every label stays the same.
        for (size_t i = 0; i < nextRows.size(); ++i) {
            if (sidebarRows[i].chevron != nextRows[i].chevron) {
                RECT bounds {};
                if (sidebar.GetItemRect(static_cast<int>(i), &bounds) != LB_ERR) {
                    sidebar.InvalidateRect(&bounds, FALSE);
                }
            }
        }
        globalPlaylistRow = nextHeading;
        sidebarRows = std::move(nextRows);
        int active = ActiveRow();

        if (sidebar.GetCurSel() != active) {
            sidebar.SetCurSel(active);
        }

        return;
    }

    // The chevron stays under the pointer while its branch opens or closes.
    if (hoverChevronRow != toggledRow) {
        hoverChevronRow = -1;
    }
    const bool release = pressedActionRow >= 0 && GetCapture() == sidebar;
    hoverActionRow = pressedActionRow = dropPlaylistRow = -1;
    if (release) {
        ReleaseCapture();
    }

    // The list box can draw synchronously after each deletion. Paint once
    // when the new tab's rows, selection and scroll position agree.
    const bool redraw = (sidebar.GetStyle() & WS_VISIBLE) != 0;
    const int change = nextHeading - globalPlaylistRow;
    const bool moving = redraw && toggledRow >= 0 && change != 0;
    if (moving) {
        wtl::BeginSidebarRows(sidebar, toggledRow + 1, std::max(0, -change), toggledRow + 1, std::max(0, change));
    }
    if (redraw) {
        sidebar.SetRedraw(FALSE);
    }

    while (sidebar.GetCount() > static_cast<int>(prefix + suffix)) {
        sidebar.DeleteString(static_cast<int>(prefix));
    }

    globalPlaylistRow = nextHeading;
    sidebarRows = std::move(nextRows);

    for (size_t i = prefix; i < labels.size() - suffix; ++i) {
        sidebar.InsertString(static_cast<int>(i), labels[i].c_str());
    }

    const int active = ActiveRow();
    sidebar.SetCurSel(active);

    if (top >= 0 && top < sidebar.GetCount()) {
        // Keep a keyboard-activated source visible when its branch closes.
        sidebar.SetTopIndex(toggledRow >= 0 && active >= 0 ? std::min(top, active) : top);
    }

    // Inserting playlists below a source doesn't move the pointer. Keep
    // the hover on its visible row even if the scroll position was clamped.
    if (hoverSidebarRow >= 0) {
        hoverSidebarRow += sidebar.GetTopIndex() - top;
        if (hoverChevronRow != hoverSidebarRow) {
            hoverChevronRow = -1;
        }
        if (hoverSidebarRow < 0 || size_t(hoverSidebarRow) >= sidebarRows.size() || IsSidebarHeading(hoverSidebarRow)) {
            hoverSidebarRow = -1;
        }
    }

    if (redraw) {
        sidebar.SetRedraw(TRUE);
        if (moving) {
            wtl::AnimateSidebarRows(sidebar);
        }
        sidebar.RedrawWindow(nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_NOERASE);
    }
}

void Navigation::RememberTabView() {
    if (showQueue) {
        tabView = TabView::NowPlaying;
    }
    else {
        tabView = selectedPlaylist || SelectedSource() ? TabView::LibrarySpecific : TabView::AllTracks;
    }
}

void Navigation::RestoreTabView(int64_t playlist, bool combined) {
    // Only the two built-in rows can follow the user to another library.
    showQueue = tabView == TabView::NowPlaying;
    selectedPlaylist = tabView == TabView::LibrarySpecific ? playlist : 0;
    playlistInCombinedList = selectedPlaylist && combined;
    if (tabView == TabView::AllTracks) {
        SelectSource(std::nullopt);
    }
}

std::optional<int32_t> Navigation::SelectedSource() const {
    const auto entry = selectedSources.find(sourceOwner);
    if (entry == selectedSources.end()) {
        return std::nullopt;
    }

    return entry->second;
}

std::optional<int32_t> Navigation::SourceAt(int row) const {
    if (row >= 0 && size_t(row) < sidebarRows.size()) {
        const int index = sidebarRows[row].source;
        if (index >= 0 && size_t(index) < sourceEntries.size()) {
            return sourceEntries[index].first;
        }
    }
    return std::nullopt;
}

int Navigation::SourceRow(int32_t source) const {
    for (size_t i = 0; i < sidebarRows.size(); ++i) {
        if (SourceAt(static_cast<int>(i)) == source) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void Navigation::ToggleSource(int row) {
    const auto source = SourceAt(row);
    if (source) {
        auto& expanded = expandedSources[sourceOwner];
        if (sidebarRows[row].chevron == wtl::SidebarChevron::Expanded) {
            expanded.erase(*source);
        }
        else {
            expanded.insert(*source);
        }
    }
}

void Navigation::SelectSource(std::optional<int32_t> source) {
    if (source) {
        selectedSources[sourceOwner] = *source;
    }
    else {
        selectedSources.erase(sourceOwner);
    }
}
