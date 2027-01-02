#import "Browser.h"
#include <shared/LocalDaemon.h>
#import <QuartzCore/CATransaction.h>
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <algorithm>
#include <filesystem>

namespace {
using appkit::categoryPageSize;
using appkit::DataRefresh;
constexpr size_t requestRadius = 4 * categoryPageSize;
constexpr size_t cacheLeadingMargin = 2 * categoryPageSize;
constexpr NSTimeInterval searchDelay = 0.14;
using appkit::searchInset;
Browser *host(void *data) { return (__bridge Browser *)data; }

std::filesystem::path runtimePath() {
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string exe(size, '\0');
    _NSGetExecutablePath(exe.data(), &size);
    auto dir = std::filesystem::canonical(exe.c_str()).parent_path();

    /* the development bundle shares the terminal player's core. the distribution
    bundles its own. both keep plugins next to the library that loads them. */
    Dl_info core {};
    if (dir.filename() == "MacOS" && dladdr(reinterpret_cast<const void *>(&mc_context_create), &core)) {
        return std::filesystem::path(core.dli_fname).parent_path() / "plugins";
    }
    return dir / "musikcore/plugins";
}
} // namespace

std::string appkit::RuntimeDirectory() {
    return runtimePath().parent_path().string();
}

void TableScrollPosition::Save(NSTableView *table) {
    /* a quick tab switch can leave the previous library's rows on screen until this table loads. */
    if (!this->pending) {
        /* AppKit places the header over row zero at a document offset of zero.
        store the distance from the top of the header instead. */
        this->pending = table.visibleRect.origin;
        this->pending->y += NSHeight(table.headerView.frame);
    }
}

void TableScrollPosition::Restore(NSTableView *table) {
    if (this->pending) {
        NSPoint point = *this->pending;
        point.y -= NSHeight(table.headerView.frame);
        [table scrollPoint:point];
        this->pending.reset();
    }
}

void TableScrollPosition::ScrollToTop(NSTableView *table) {
    if (this->pending) {
        this->pending->y = 0;
    } else if (table.numberOfRows) {
        [table scrollRowToVisible:0];
    }
}

bool TrackRow::Unavailable() const {
    /* a missing page is still loading. a completed queue row with no fields is unavailable. */
    return origin.offline ||
           (origin.label && item && !item->Title().data() && !item->Artist().data() && !item->Album().data() &&
            !item->Duration() && !item->Value(MC_TRACK_FIELD_SOURCE_ID).data());
}

id TrackRow::Value(NSString *column) const {
    if ([column isEqual:@"Library"]) {
        if (!origin.label.length && Unavailable()) {
            return @"offline";
        }
        return origin.label ?: @"";
    }
    if (Unavailable()) {
        return origin.offline && [column isEqual:@"Title"] ? @"Disconnected" : @"—";
    }
    if (!item) {
        return @"";
    }
    if ([column isEqual:@"#"]) {
        return item->TrackNumber() ? @(item->TrackNumber().value()) : @"";
    }
    if ([column isEqual:@"Artist"]) {
        return Text(item->Artist());
    }
    if ([column isEqual:@"Album"]) {
        return Text(item->Album());
    }
    if ([column isEqual:@"Genre"]) {
        return Text(item->Genre());
    }
    if ([column isEqual:@"Time"]) {
        return Time(item->Duration().value_or(std::chrono::seconds(0)).count());
    }
    if ([column isEqual:@"Rating"]) {
        NSUInteger rating = std::clamp<int64_t>(item->Rating().value_or(0), 0, MC_TRACK_RATING_MAX);
        return
            [[@"★★★★★" substringToIndex:rating] stringByAppendingString:[@"•••••" substringFromIndex:rating]];
    }
    return Text(item->Title());
}

@implementation Browser
- (void)setQueueDropTarget:(BOOL)active {
    if (_queueDropTarget != active) {
        _queueDropTarget = active;
        [sidebar setNeedsDisplayInRect:[sidebar rectOfRow:appkit::queueRow]];
    }
}
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    activity = [NSMutableArray array];
    ApplyAppKitTheme(AppKitThemeIndex());
    /* macOS supplies the Dock icon for an app bundle. the command-line build
    draws its own and needs a little less padding to match the system frame. */
    NSBundle *bundle = NSBundle.mainBundle;
    if (!bundle.bundleIdentifier) {
        NSURL *url = [bundle URLForResource:@"musikcube" withExtension:@"icns" subdirectory:@"resources"];
        NSImage *icon = url ? [[NSImage alloc] initWithContentsOfURL:url] : nil;
        if (icon) {
            auto drawIcon = ^BOOL(NSRect bounds) {
                constexpr CGFloat dockScale = 1.025;
                CGFloat inset = NSWidth(bounds) * (1 - dockScale) / 2;
                [icon drawInRect:NSInsetRect(bounds, inset, inset)];
                return YES;
            };
            NSApp.applicationIconImage = [NSImage imageWithSize:icon.size flipped:NO drawingHandler:drawIcon];
        }
    }
    [self buildMenus];
    [self buildWindow];
    [self configureDragging];
    bool setupDefaultLibrary = false;
    try {
        categoryStates[0].field = MC_TRACK_FIELD_GENRE;
        categoryStates[1].field = MC_TRACK_FIELD_ARTIST;
        categoryStates[2].field = MC_TRACK_FIELD_ALBUM;
        mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
        auto path = runtimePath().string();
        options.plugin_directory = path.c_str();
        options.flags = MC_CONTEXT_ENABLE_LOGGING;
        options.log_user_data = (__bridge void *)self;
        options.log = [](void *p, mc_log_level level, mc_string_view tag, mc_string_view message) {
            if (level < MC_LOG_WARNING) {
                return;
            }
            Browser *app = host(p);
            NSString *line = [NSString
                stringWithFormat:@"%@ · %@", Text(api::AsStringView(tag)), Text(api::AsStringView(message))];
            dispatch_async(dispatch_get_main_queue(), ^{
                if (!app->closing) {
                    [app record:line];
                }
            });
        };
        options.wakeup = [](void *data) {
            Browser *app = host(data);
            dispatch_async(dispatch_get_main_queue(), ^{
                if (app->core && !app->closing) {
                    app->dispatching = true;
                    auto result = app->core->Dispatch();
                    app->dispatching = false;
                    [app applyDataRefresh];
                    [app report:result];
                }
            });
        };
        options.wakeup_user_data = (__bridge void *)self;
        api::Settings settings(MC_SETTINGS_APPLICATION);
        core = musik::cube::daemon::WithoutLocalSession(settings, [&] {
            return std::make_unique<api::Context>(options);
        });
        rows = [[TrackResults alloc] initWithContext:*core table:tracks status:status owner:self];
        playback = std::make_unique<api::Playback>(core->GetPlayback());
        void *owner = (__bridge void *)self;
        playbackListener =
            playback->RegisterListener([owner](const mc_playback_event &notification) {
                if (host(owner)->closing) {
                    return;
                }
                host(owner)->pendingRefresh.PlaybackChanged(notification.type == MC_PLAYBACK_CHANGED_TRACK ||
                    notification.type == MC_PLAYBACK_CHANGED_TARGET);
            });
        queueListener = playback->RegisterQueueListener([owner](const mc_play_queue_event &) {
            Browser *app = host(owner);
            if (app->closing) {
                return;
            }
            if (app->queueRemoval.Pending()) {
                try {
                    [app reportQueueError:app->queueRemoval.Continue(*app->playback)];
                } catch (const api::Error &error) {
                    app->queueRemoval = {};
                    [app reportQueueError:error.Result()];
                }
            }
            app->pendingRefresh.QueueChanged();
        });
        playlistListener = core->RegisterPlaylistListener([owner](const mc_playlist_event& notification) {
            Browser *app = host(owner);
            if (app->closing || notification.type > MC_PLAYLIST_DELETED) {
                return;
            }
            if (notification.type == MC_PLAYLIST_CONTENTS_CHANGED) {
                app->pendingRefresh.PlaylistContentsChanged(notification.payload.playlist_id);
            } else {
                app->pendingRefresh.PlaylistsChanged();
            }
        });
        auto &initial = localTabs.emplace(musik::cube::DefaultLocalLibrary,
            [self localTab:core->GetDefaultLocalLibrary() identity:musik::cube::DefaultLocalLibrary]).first->second;
        core->SetLibrary(initial.origin);
        [self displayLibrary:core->GetLibrary()];
        [self startSpectrum];

        [self updateTransport];
        [self updateArt];
        [self restoreLibraryTabs];
        setupDefaultLibrary = !daemonTab && appkit::SavedLibraries().NeedsDefaultLibrarySetup(*core);
    } catch (const std::exception &error) {
        [self presentError:Text(error.what())];
    }

    /* prepare the themed frame, including the docked headers, before ordering the window. */
    [window layoutIfNeeded];
    [window displayIfNeeded];
    ShowPlayerWindow(window);
    [self setMenuBarEnabled:[appkit::Preferences()[appkit::closeToMenuBarKey] boolValue]];
    if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) {
        [NSApp activateIgnoringOtherApps:YES];
    }
    if (setupDefaultLibrary) {
        [self librarySettings:nil];
    }
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app {
    return menuBarItem == nil;
}
- (void)applicationWillTerminate:(NSNotification *)note {
    closing = true;
    [self setMenuBarEnabled:NO];
    [sidebar resetAnimations];
    /* send the hide to WindowServer before audio teardown blocks the main thread. */
    for (NSWindow *panel in NSApp.windows) {
        if (panel.visible) {
            panel.animationBehavior = NSWindowAnimationBehaviorNone;
            [panel orderOut:nil];
        }
    }
    [CATransaction flush];

    NSMutableArray *columns = [NSMutableArray array];
    for (NSTableColumn *column in tracks.tableColumns) {
        [columns addObject:@{@"Identifier" : column.identifier, @"Width" : @(column.width)}];
    }
    appkit::SetPreference(@"TrackColumns", columns);
    appkit::SetPreference(@"WindowFrame", window.stringWithSavedFrame);
    appkit::SavePreferences();

    [smartEditor invalidate];
    [self cancelPlaylistEdit];
    [spectrumTimer invalidate];
    [clockTimer invalidate];
    [visualizerTimer invalidate];
    if (core) {
        mc_visualizer_set_spectrum_enabled(core->Get(), false);
    }
    ++libraryGeneration;
    ++artVersion;
    for (auto &category : categoryStates) {
        ++category.generation;
    }
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    [NSNotificationCenter.defaultCenter removeObserver:self];
    [self clearTracks];
    rows = nil;
    activeTrack.reset();
    uriPlayer.reset();
    queueRemoval = {};
    playback.reset();
    playbackListener.UnregisterListener();
    queueListener.UnregisterListener();
    playlistListener.UnregisterListener();
    equalizerListener.UnregisterListener();
    library.reset();
    localTabs.clear();
    [self shutdownRemoteLibraries];
    if (core) {
        api::Settings settings(MC_SETTINGS_APPLICATION);
        musik::cube::daemon::WithoutLocalSession(settings, [&] { return core->Shutdown(); });
    }
    core.reset();
}
- (void)report:(mc_result)result {
    if (result != MC_OK && result != MC_ERROR_CANCELLED && !closing) {
        [self presentError:Text(api::Error(result).what())];
    }
}
- (void)reportQueueError:(mc_result)result {
    if (closing || result == MC_OK || result == MC_ERROR_CANCELLED) {
        return;
    }
    switch (result) {
    case MC_ERROR_NOT_FOUND:
        [self presentError:@"The selected track is unavailable."];
        break;
    case MC_ERROR_BUSY:
    case MC_ERROR_IN_FLIGHT:
        [self presentError:@"The queue is busy. Try again when the current change finishes."];
        break;
    case MC_ERROR_IO:
        [self presentError:@"Could not reach the playback service. Check the connection and try again."];
        break;
    case MC_ERROR_LIBRARY_MISMATCH:
        [self presentError:@"Choose tracks from the server that controls playback."];
        break;
    case MC_ERROR_STALE_SNAPSHOT:
        [self presentError:@"The queue changed. Select the tracks again."];
        break;
    default:
        [self report:result];
        break;
    }
}
- (void)presentError:(NSString *)message {
    [self record:message];
    status.stringValue = message;
    NSLog(@"musikcube-appkit: %@", message);
}
- (BOOL)browsingRemote {
    return activeRemote != nil;
}
- (void)displayLibrary:(std::optional<api::Library>)selection {
    [smartEditor invalidate];
    [self cancelPlaylistEdit];
    [sidebar resetAnimations];
    searchOrigin.reset();
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(refresh) object:nil];
    ++libraryGeneration;
    ++listVersion;
    sidebarRead = DataRefresh::Sidebar::None;
    playlistsPending = false;
    pendingRefresh.LibraryChanged();
    scanRefresh = ScanRefresh::None;
    library = std::move(selection);
    revealSavedPlaylist = false;
    libraryCapabilities = 0;
    restoringView = false;
    if (library) {
        try {
            auto details = library->GetStatus();
            libraryCapabilities = details.capabilities;
            auto &view = [self libraryView];
            if (view.uuid != details.uuid) {
                view = {};
                view.uuid = details.uuid;
            }
            restoringView = !showingQueue && (view.savedSource || view.savedPlaylist);
        } catch (const api::Error &error) {
            [self report:error.Result()];
        }
    }
    sidebar.enabled = search.enabled = library.has_value();
    nestedPlaylist = false;
    playlist = 0;
    source.reset();

    /* keep the labels visible without letting old IDs act on the new library. */
    for (auto &row : sourcePaneRows) {
        if (row.kind == SourcePaneRow::Source || row.kind == SourcePaneRow::Playlist) {
            row.kind = SourcePaneRow::Pending;
        }
    }
    playlists.clear();
    sources.clear();
    [sidebar layoutActions];
    if (sourcePaneRows.empty() || !library) {
        [self reloadSidebar];
    }
    internalDrag = NO;
    if (!showingQueue) {
        [self clearTracks];
    }
    for (auto &c : categoryStates) {
        [self clearCategory:c];
        c.selection.clear();
        c.nameFilter.clear();
        [self cancelFilter:c];
    }
    if (!library) {
        /* an explicitly selected offline tab has no rows or actions from the previous library. */
        dockView.showsCategories = NO;
        for (NSUInteger i = 0; i < panes.count; ++i) {
            [panes[i] reloadData];
        }
        [tracks reloadData];
        status.stringValue = @"Library unavailable";
        return;
    }
    library->ClearScope();
    [self refreshSidebar];
    if (!restoringView) {
        [self refresh];
    }
}
- (void)applyDataRefresh {
    auto batch = std::exchange(pendingRefresh, {});
    if (closing) {
        return;
    }

    using View = DataRefresh::View;
    auto view = View::Library;
    if (showingQueue) {
        /* an offline controller tab cannot display the shared local queue. */
        view = !playbackRemote && [self playbackMatchesTab] ? View::LocalQueue : View::RemoteQueue;
    } else if (playlist) {
        /* a newly saved smart playlist can open before its sidebar entry arrives. */
        view = batch.HasRatingChange() && ![self manualPlaylist] ? View::SmartPlaylist : View::Playlist;
    } else if (order == MC_TRACK_SEARCH_RATING_ASC || order == MC_TRACK_SEARCH_RATING_DESC) {
        view = View::RatingOrder;
    }
    const auto plan = batch.Resolve(view, playlist);
    if (plan.transport) {
        [self updateTransport];
    }
    if (plan.artwork) {
        tracks.needsDisplay = YES;
        [self updateArt];
    }
    if (plan.sidebar == DataRefresh::Sidebar::All) {
        [self refreshSidebar];
    } else if (plan.sidebar == DataRefresh::Sidebar::Playlists) {
        [self refreshPlaylists];
    }

    if (plan.queue != DataRefresh::Queue::None) {
        [self refreshQueue:plan.queue];
    }
    if (!library || restoringView) {
        return;
    }
    switch (plan.rows) {
    case DataRefresh::Rows::View:
        [self refresh];
        break;
    case DataRefresh::Rows::Filters:
        [self applyFilters];
        break;
    case DataRefresh::Rows::Tracks:
        [self refreshTracks];
        break;
    case DataRefresh::Rows::Metadata:
        [rows reloadMetadataWithSort:manualSort includingTotals:NO];
        break;
    case DataRefresh::Rows::None:
        break;
    }
    if (plan.progress && [self showingAllTracks]) {
        scanRefresh = tracks.selectedRow < 0 && plan.rows != DataRefresh::Rows::Tracks
            ? ScanRefresh::All
            : ScanRefresh::Categories;
    }
    if (scanRefresh != ScanRefresh::None) {
        [self resumeScanRefresh];
    }
}

- (void)refreshSidebar {
    if (dispatching) {
        pendingRefresh.SidebarChanged();
    } else {
        [self readSidebarIncludingSources:YES];
    }
}

- (void)refreshPlaylists {
    if (dispatching) {
        pendingRefresh.PlaylistsChanged();
    } else if (sidebarRead == DataRefresh::Sidebar::All) {
        /* let the joined read deliver its sources before replacing its playlists. */
        playlistsPending = true;
    } else {
        [self readSidebarIncludingSources:NO];
    }
}

- (void)readSidebarIncludingSources:(BOOL)includeSources {
    if (!library || closing) {
        return;
    }
    /* the Playlists heading moves when sources arrive. update both lists in one draw. */
    struct SidebarLists {
        std::optional<std::vector<api::SourceEntry>> sources;
        std::optional<std::vector<api::PlaylistEntry>> playlists;
        int remaining;
    };
    auto lists = std::make_shared<SidebarLists>();
    lists->remaining = includeSources ? 2 : 1;
    sidebarRead = includeSources ? DataRefresh::Sidebar::All : DataRefresh::Sidebar::Playlists;
    playlistsPending = false;
    auto scope = activeRemote ? std::nullopt : source;
    auto finish = [self, lists, scope, ticket = ++listVersion](mc_result result) {
        if (closing || ticket != listVersion) {
            return;
        }
        [self report:result];
        if (--lists->remaining != 0) {
            return;
        }
        sidebarRead = DataRefresh::Sidebar::None;
        if (lists->sources) {
            sources = std::move(*lists->sources);
        }
        /* a write can arrive in the same dispatch as an older list. that list could
        otherwise evict the playlist the save callback just opened. */
        if (std::exchange(playlistsPending, false) || pendingRefresh.HasSidebarChange()) {
            [self refreshPlaylists];
            return;
        }
        if (lists->playlists) {
            auto &incoming = *lists->playlists;
            if (scope) {
                /* a scoped read replaces global playlists and one branch. an owner change
                can move an existing ID into this reply from another branch. */
                std::set<int64_t> refreshed;
                for (const auto &entry : incoming) {
                    refreshed.insert(entry.id);
                }
                for (auto &entry : playlists) {
                    if (entry.sourceId && entry.sourceId != scope && !refreshed.count(entry.id)) {
                        incoming.push_back(std::move(entry));
                    }
                }
            }
            playlists = std::move(incoming);
        }

        /* read every branch before restoring a local filter. an inactive tab may
        have lost its selected playlist while a write was completing. */
        bool refresh = restoringView;
        if (restoringView) {
            restoringView = false;
            const auto &view = [self libraryView];
            if (view.savedSource && std::any_of(sources.begin(), sources.end(), [&](const auto &item) {
                    return item.id == view.savedSource;
                }))
            {
                source = view.savedSource;
                library->SelectSources({*source});
            }
            playlist = view.savedPlaylist;
            nestedPlaylist = view.savedNested;
        }
        if (playlist && (lists->playlists || refresh)) {
            auto selected = [self selectedPlaylist];
            if (!selected) {
                playlist = 0;
                [self clearTracks];
                refresh = true;
            } else if (selected->sourceId && (nestedPlaylist || source)) {
                /* a smart playlist may have moved to a different source while away. */
                [self libraryView].expanded.insert(*selected->sourceId);
                nestedPlaylist = true;
            } else if (!selected->sourceId) {
                nestedPlaylist = false;
            }
        }
        if (refresh) {
            [self refresh];
        }
        [self reloadSidebar];
        [self libraryView].sources.Restore(sidebar);
        if (revealSavedPlaylist && lists->playlists && playlist &&
            [self playlistIndexAtRow:sidebar.selectedRow] >= 0) {
            [sidebar scrollRowToVisible:sidebar.selectedRow];
            revealSavedPlaylist = false;
        }
    };
    if (includeSources) {
        try {
            library->ListSources(
                *core, [lists, finish](mc_result r, std::vector<api::SourceEntry> values, std::string_view) {
                    if (r == MC_OK) {
                        lists->sources = std::move(values);
                    }
                    finish(r);
                });
        } catch (const api::Error &error) {
            finish(error.Result());
        }
    }
    try {
        [self playlistLibrary].ListPlaylists(
            *core, [lists, finish](mc_result r, std::vector<api::PlaylistEntry> values, std::string_view) {
                if (r == MC_OK) {
                    lists->playlists = std::move(values);
                }
                finish(r);
            });
    } catch (const api::Error &error) {
        finish(error.Result());
    }
}
- (NSInteger)playlistIndexAtRow:(NSInteger)row {
    if (row < 0 || (size_t)row >= sourcePaneRows.size() ||
        sourcePaneRows[row].kind != SourcePaneRow::Playlist) {
        return -1;
    }
    const auto &item = sourcePaneRows[row];
    if (item.index < playlists.size() && playlists[item.index].id == item.id) {
        return item.index;
    }
    auto it = std::find_if(playlists.begin(), playlists.end(), [&](const auto &entry) {
        return entry.id == item.id;
    });
    return it == playlists.end() ? -1 : it - playlists.begin();
}
- (BOOL)tableView:(NSTableView *)table shouldSelectRow:(NSInteger)row {
    if (table != sidebar) {
        return YES;
    }
    const auto *item = [self sidebarEntryAtRow:row];
    if (!item || (item->indented && ![self libraryView].expanded.count(item->parent))) {
        return NO;
    }
    auto kind = item->kind;
    return kind == SourcePaneRow::AllTracks || kind == SourcePaneRow::Queue || kind == SourcePaneRow::Source ||
           kind == SourcePaneRow::Playlist;
}
- (void)tableView:(NSTableView *)table
    willDisplayCell:(id)cell
     forTableColumn:(NSTableColumn *)column
                row:(NSInteger)row {
    if (table == sidebar) {
        BOOL heading = sourcePaneRows.at(row).kind == SourcePaneRow::Heading;
        [cell setFont:heading ? [NSFont boldSystemFontOfSize:appkit::secondaryFontSize]
                              : [NSFont systemFontOfSize:appkit::bodyFontSize]];
        [cell setTextColor:heading ? NSColor.secondaryLabelColor : NSColor.labelColor];
    } else if (table != tracks && [panes containsObject:table]) {
        CGFloat size = [cell font].pointSize;
        [cell setFont:row == 0 ? [NSFont boldSystemFontOfSize:size] : [NSFont systemFontOfSize:size]];
    }
}
- (void)layoutSearch {
    if (sidebar.numberOfRows <= appkit::searchRow) {
        return;
    }
    /* the blank splitter visually extends the docked sidebar on its inner edge. */
    CGFloat left = searchInset;
    if (!AppKitLiquidGlass() && sideView.superview == dockView) {
        bool atLeft = NSMinX(sideView.frame) == 0;
        bool atRight = NSMaxX(sideView.frame) >= floor(NSWidth(dockView.bounds));
        left += (atLeft - atRight) * dockView.dividerThickness / 2;
    }
    NSRect slot = [sidebar rectOfRow:appkit::searchRow];
    search.frame =
        NSMakeRect(left, NSMinY(slot), std::max(0., NSWidth(slot) - 2 * searchInset), NSHeight(slot));
}
- (const SourcePaneRow *)sidebarEntryAtRow:(NSInteger)row {
    return row >= 0 && (size_t)row < sourcePaneRows.size() ? &sourcePaneRows[row] : nullptr;
}
- (void)toggleSource:(int32_t)identity {
    if (!library || closing) {
        return;
    }
    [self cancelPlaylistEdit];
    for (size_t i = 0; i < sourcePaneRows.size(); ++i) {
        const auto &entry = sourcePaneRows[i];
        if (entry.kind != SourcePaneRow::Source || entry.id != identity) {
            continue;
        }
        if (entry.childCount) {
            auto &expanded = [self libraryView].expanded;
            if (entry.expanded) {
                expanded.erase(identity);
            } else {
                expanded.insert(identity);
            }
            [sidebar toggleBranch:identity expanded:!entry.expanded];
        }
        if (source == identity && !playlist && !showingQueue) {
            if (entry.childCount) {
                [self reloadSidebar];
            }
        } else {
            [sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
        }
        return;
    }
}
- (void)reloadSidebar {
    using Row = SourcePaneRow;
    NSInteger selected = showingQueue ? appkit::queueRow : appkit::allTracksRow;
    sourcePaneRows = {
        {Row::Heading, 0, @"Library"},
        {Row::AllTracks, 0, @"All tracks", @"view-media-track"},
        {Row::Queue, 0, @"Now Playing", @"view-media-queue"},
        {Row::Search, 0, search.placeholderString, @"edit-find"},
        {Row::Heading, 1, @"Browse by source"},
    };
    /* sort once so both copies use the same natural order and ID tie-break. */
    std::vector<Row> ordered;
    ordered.reserve(playlists.size());
    for (size_t i = 0; i < playlists.size(); ++i) {
        const auto &entry = playlists[i];
        ordered.push_back({Row::Playlist, i, Text(entry.name),
                           entry.kind == MC_PLAYLIST_SMART ? @"lightbulb" : @"view-media-playlist", entry.id});
    }
    std::sort(ordered.begin(), ordered.end(), [self](const Row &a, const Row &b) {
        const auto &left = playlists[a.index];
        const auto &right = playlists[b.index];
        if (left.kind != right.kind) {
            return left.kind == MC_PLAYLIST_SMART;
        }
        auto comparison = [a.title localizedStandardCompare:b.title];
        return comparison == NSOrderedSame ? left.id < right.id : comparison == NSOrderedAscending;
    });
    std::map<int32_t, std::vector<Row>> branches;
    for (const auto &row : ordered) {
        if (auto owner = playlists[row.index].sourceId) {
            branches[*owner].push_back(row);
        }
    }
    auto addPlaylist = [&](const Row &row) {
        if (playlist == row.id && (selected == appkit::allTracksRow || nestedPlaylist == row.indented)) {
            selected = sourcePaneRows.size();
        }
        sourcePaneRows.push_back(row);
    };
    const auto &expanded = [self libraryView].expanded;
    for (size_t i = 0; i < sources.size(); ++i) {
        auto identity = sources[i].id;
        auto &children = branches[identity];
        if (source == identity && !playlist && !showingQueue) {
            selected = sourcePaneRows.size();
        }
        NSString *title = Text(sources[i].label);
        Row parent{Row::Source, i, title, [title containsString:@"CD"] ? @"media-optical-audio" : @"folder",
                   identity};
        parent.childCount = children.size();
        parent.expanded = expanded.count(identity);
        sourcePaneRows.push_back(parent);
        if (parent.expanded || [sidebar animatingBranch:identity]) {
            for (size_t j = 0; j < children.size(); ++j) {
                auto &row = children[j];
                row.parent = identity;
                row.indented = true;
                row.childIndex = j;
                row.childCount = children.size();
                addPlaylist(row);
            }
        }
        if (playlistEditor && !playlistEditor.playlistID && playlistEditor.source == identity) {
            Row draft{Row::Draft};
            draft.indented = true;
            sourcePaneRows.push_back(draft);
        }
    }
    sourcePaneRows.push_back({Row::Heading, appkit::playlistHeading, @"Playlists"});
    for (const auto &row : ordered) {
        if (!source || !playlists[row.index].sourceId) {
            addPlaylist(row);
        }
    }
    if (playlistEditor && !playlistEditor.playlistID && !playlistEditor.source) {
        sourcePaneRows.push_back({Row::Draft});
    }
    suppress = true;
    [sidebar reloadData];
    [sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:selected] byExtendingSelection:NO];
    suppress = false;
    [sidebar syncSelection];
    [self layoutSearch];
    [self layoutPlaylistControls];
}
- (void)layoutPlaylistControls {
    [sidebar layoutActions];
    if (playlistEditor) {
        for (size_t i = 0; i < sourcePaneRows.size(); ++i) {
            const auto &row = sourcePaneRows[i];
            if (row.kind == SourcePaneRow::Draft ||
                (row.kind == SourcePaneRow::Playlist && row.id == playlistEditor.playlistID &&
                 row.indented == playlistEditor.source.has_value()))
            {
                [playlistEditor positionIn:sidebar row:i];
                return;
            }
        }
        [self cancelPlaylistEdit];
    }
}
- (BOOL)handleCategoryKeyInTable:(NSTableView *)table event:(NSEvent *)event {
    NSUInteger i = [panes indexOfObjectIdenticalTo:table];
    if (i == NSNotFound || closing || !library || showingQueue || playlist ||
        (event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl)))
    {
        return NO;
    }
    NSString *input = event.characters;
    /* starting on the reset row would leave Down stuck with no selection. */
    if (!table.numberOfSelectedRows && input.length == 1 &&
        [input characterAtIndex:0] == NSDownArrowFunctionKey)
    {
        if (table.numberOfRows > 1) {
            [table selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
            [table scrollRowToVisible:1];
        }
        return YES;
    }
    if (event.modifierFlags & NSEventModifierFlagFunction) {
        return NO;
    }
    NSString *filter = Text(categoryStates[i].nameFilter);
    if ([input isEqual:@"\e"]) {
        if (!filter.length) {
            return NO;
        }
        filter = @"";
    } else if ([input isEqual:@"\x7f"] || [input isEqual:@"\b"]) {
        if (!filter.length) {
            return YES;
        }
        NSRange last = [filter rangeOfComposedCharacterSequenceAtIndex:filter.length - 1];
        filter = [filter substringToIndex:last.location];
    } else {
        if (!input.length ||
            [input rangeOfCharacterFromSet:NSCharacterSet.controlCharacterSet].location != NSNotFound)
        {
            return NO;
        }
        filter = [filter stringByAppendingString:input];
    }
    [self setCategoryFilter:filter atIndex:i];
    return YES;
}

- (void)setCategoryFilter:(NSString *)text atIndex:(NSUInteger)i {
    auto &category = categoryStates[i];
    category.nameFilter = text.UTF8String;
    /* typing replaces the selected values and any choices made under them. */
    if (!category.selection.empty()) {
        for (auto &other : categoryStates) {
            if (other.selectionOrder >= category.selectionOrder) {
                other.selection.clear();
            }
        }
    }
    panes[i].headerView.needsDisplay = YES;
    auto &positions = [self libraryView];
    for (NSUInteger j = 0; j < panes.count; ++j) {
        positions.categories[j].ScrollToTop(panes[j]);
    }
    positions.tracks.ScrollToTop(tracks);
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(refresh) object:nil];
    filterText = search.stringValue.UTF8String;
    [self cancelFilter:category];
    if (category.nameFilter.empty()) {
        [self applyFilters];
    } else {
        [self resolveFilter:i];
    }
}

- (void)cancelFilter:(Category &)category {
    if (category.filterRequest) {
        core->Cancel(std::exchange(category.filterRequest, 0));
    }
    category.matchingKeys.clear();
}

/* nameFilter limits one category query. other panes and the track search need
the keys for every matching value, including those outside the visible page. */
- (void)resolveFilter:(NSUInteger)i {
    auto &category = categoryStates[i];
    api::RelatedCategoriesQuery query;
    query.field = category.field;
    query.nameFilter = category.nameFilter;
    query.offset = category.matchingKeys.size();
    query.limit = MC_CATEGORY_QUERY_MAX_LIMIT;
    auto request = std::make_shared<mc_request_id>(0);
    try {
        *request = library->GetRelatedCategories(
            *core, query, [self, i, request](mc_result result, api::CategoryPage page, std::string_view) {
                auto &state = categoryStates[i];
                if (closing || state.filterRequest != *request) {
                    return;
                }
                state.filterRequest = 0;
                if (result != MC_OK || page.total > MC_LIBRARY_FILTER_MAX_SELECTIONS ||
                    (page.entries.empty() && state.matchingKeys.size() < page.total))
                {
                    state.matchingKeys.clear();
                    [self applyFilters];
                    if (result != MC_OK) {
                        [self report:result];
                    } else {
                        [self presentError:@"Could not load all matches. Try a more specific category filter."];
                    }
                    return;
                }
                for (const auto &entry : page.entries) {
                    state.matchingKeys.push_back(entry.key);
                }
                if (state.matchingKeys.size() < page.total) {
                    [self resolveFilter:i];
                } else {
                    [self applyFilters];
                }
            });
        category.filterRequest = *request;
    } catch (const api::Error &error) {
        category.matchingKeys.clear();
        [self applyFilters];
        [self presentError:Text(error.what())];
    }
}

- (BOOL)resolvingFilters {
    for (const auto &category : categoryStates) {
        if (category.filterRequest) {
            return YES;
        }
    }
    return NO;
}

- (void)applyFilters {
    if ([self resolvingFilters]) {
        return;
    }
    if (dispatching) {
        pendingRefresh.FiltersResolved();
        return;
    }
    for (NSUInteger i = 0; i < panes.count; ++i) {
        [self resetCategory:i];
    }
    [self refreshTracks];
}

- (std::optional<api::LibraryFilter>)filterExcept:(NSInteger)excluded {
    api::LibraryFilter result;
    result.trackFilter = filterText;
    for (NSInteger i = 0; i < (NSInteger)categoryStates.size(); ++i) {
        if (i == excluded) {
            continue;
        }
        const auto &category = categoryStates[i];
        size_t count = category.selection.empty() ? category.matchingKeys.size() : category.selection.size();
        if (count > MC_LIBRARY_FILTER_MAX_SELECTIONS - result.selections.size()) {
            if (excluded < 0) {
                [self presentError:@"Too many matches. Try a more specific category filter."];
            }
            return std::nullopt;
        }
        if (!category.selection.empty()) {
            for (auto key : category.selection) {
                result.selections.push_back({category.field, key});
            }
        } else if (!category.nameFilter.empty()) {
            /* an empty SDK selection would show every track when no names matched. */
            if (category.filterRequest || category.matchingKeys.empty()) {
                if (excluded < 0) {
                    status.stringValue = @"0 tracks";
                }
                return std::nullopt;
            }
            for (auto key : category.matchingKeys) {
                result.selections.push_back({category.field, key});
            }
        }
    }
    return result;
}
- (BOOL)showingAllTracks {
    if (closing || !library || activeRemote || restoringView || source || playlist || showingQueue ||
        search.stringValue.length || !filterText.empty())
    {
        return NO;
    }
    return std::all_of(categoryStates.begin(), categoryStates.end(), [](const Category &category) {
        return category.selection.empty() && category.nameFilter.empty();
    });
}

- (BOOL)canRefreshScanTracks {
    return tracks.selectedRow < 0 && [self showingAllTracks];
}

- (void)resumeScanRefresh {
    if (![self showingAllTracks]) {
        scanRefresh = ScanRefresh::None;
        return;
    }

    /* the last outstanding read will try again. don't cancel an earlier batch to start this one. */
    if (rows.pending || rows.refreshingForScan) {
        return;
    }
    for (const auto &category : categoryStates) {
        if (!category.pending.empty()) {
            return;
        }
    }

    const auto refresh = std::exchange(scanRefresh, ScanRefresh::None);
    if (refresh == ScanRefresh::All && tracks.selectedRow < 0) {
        [rows refreshForScan:*library order:order];
    }
    for (NSUInteger i = 0; i < panes.count; ++i) {
        [self refreshVisibleCategory:i];
    }
}

- (void)refreshVisibleCategory:(NSUInteger)i {
    auto &state = categoryStates[i];
    auto *table = panes[i];
    NSRange visible = [table rowsInRect:table.visibleRect];
    /* row zero is the All row. keep the visible pages until each replacement arrives. */
    size_t first = visible.length && visible.location ? visible.location - 1 : 0;
    size_t last = visible.length && NSMaxRange(visible) > 1 ? NSMaxRange(visible) - 2 : first;
    first -= first % categoryPageSize;
    for (auto it = state.pages.begin(); it != state.pages.end();) {
        if (it->first < first || it->first > last) {
            it = state.pages.erase(it);
        }
        else {
            ++it;
        }
    }
    for (size_t offset = first; offset <= last; offset += categoryPageSize) {
        [self loadCategory:i offset:offset refreshing:YES];
    }
}

- (void)clearCategory:(Category &)c {
    ++c.generation;
    for (auto [offset, request] : c.pending) {
        core->Cancel(request);
    }
    c.pending.clear();
    c.pages.clear();
    c.count = 0;
}

- (void)resetCategory:(NSUInteger)i {
    [self clearCategory:categoryStates[i]];
    panes[i].headerView.needsDisplay = YES;
    [self loadCategory:i offset:0 refreshing:NO];
}
- (void)loadCategory:(NSUInteger)i offset:(size_t)offset refreshing:(BOOL)refreshing {
    auto &c = categoryStates[i];
    if (c.pending.count(offset) || (!refreshing && c.pages.count(offset)) || !library || closing ||
        [self resolvingFilters])
    {
        return;
    }
    auto filter = [self filterExcept:i];
    if (!filter) {
        suppress = true;
        [panes[i] reloadData];
        [panes[i] deselectAll:nil];
        suppress = false;
        return;
    }
    api::RelatedCategoriesQuery query;
    query.field = c.field;
    query.filter = std::move(*filter);
    query.nameFilter = c.nameFilter;
    query.offset = offset;
    query.limit = categoryPageSize;
    /* discard obsolete requests when a fast scroll jumps to a different set of pages. */
    for (auto it = c.pending.begin(); it != c.pending.end();) {
        if (it->first + requestRadius < offset || it->first > offset + requestRadius) {
            core->Cancel(it->second);
            it = c.pending.erase(it);
        } else {
            ++it;
        }
    }
    auto version = c.generation;
    auto request = std::make_shared<mc_request_id>(0);
    *request = library->GetRelatedCategories(*core, query,
        [self, i, version, offset, request, refreshing](mc_result r, api::CategoryPage page, std::string_view) {
            auto &state = categoryStates[i];
            if (closing || version != state.generation) {
                return;
            }
            auto pending = state.pending.find(offset);
            if (pending == state.pending.end() || pending->second != *request) {
                return;
            }
            state.pending.erase(pending);
            if (r != MC_OK || (refreshing && ![self showingAllTracks])) {
                [self report:r];
                return;
            }
            state.count = page.total;
            state.pages[offset] = std::move(page);
            auto *table = panes[i];
            table.headerView.needsDisplay = YES;
            suppress = true;
            [table noteNumberOfRowsChanged];
            [self libraryView].categories[i].Restore(table);
            NSRange visible = [table rowsInRect:table.visibleRect];
            for (auto it = state.pages.begin(); it != state.pages.end();) {
                if (it->first + cacheLeadingMargin < visible.location ||
                    it->first > NSMaxRange(visible) + categoryPageSize) {
                    it = state.pages.erase(it);
                } else {
                    ++it;
                }
            }
            NSRange redraw =
                NSIntersectionRange(NSMakeRange(offset + 1, categoryPageSize), NSMakeRange(0, state.count + 1));
            if (redraw.length) {
                [table reloadDataForRowIndexes:[NSIndexSet indexSetWithIndexesInRange:redraw]
                                 columnIndexes:[NSIndexSet indexSetWithIndex:0]];
            }
            NSMutableIndexSet *selected = [NSMutableIndexSet indexSet];
            for (auto &[start, loaded] : state.pages) {
                for (size_t j = 0; j < loaded.entries.size(); ++j) {
                    if (state.selection.count(loaded.entries[j].key)) {
                        [selected addIndex:start + j + 1];
                    }
                }
            }
            [table selectRowIndexes:selected byExtendingSelection:NO];
            suppress = false;
        });
    c.pending.emplace(offset, *request);
}
- (void)refresh {
    scanRefresh = ScanRefresh::None;
    if (!core || !library || closing) {
        return;
    }
    if (dispatching) {
        pendingRefresh.ViewChanged();
        return;
    }
    [tracks tableColumnWithIdentifier:@"Library"].hidden = !showingQueue;
    filterText = search.stringValue.UTF8String;
    dockView.showsCategories = !(showingQueue || playlist);
    for (auto &category : categoryStates) {
        [self cancelFilter:category];
    }
    if (!dockView.showsCategories) {
        [self refreshTracks];
        return;
    }
    for (NSUInteger i = 0; i < panes.count; ++i) {
        if (!categoryStates[i].nameFilter.empty()) {
            [self resolveFilter:i];
        }
    }
    [self applyFilters];
}
- (void)clearTracks {
    [rows clear];
    spectrumView.hidden = YES;
    queue.reset();
    manualSort = nil;
    selectionIds.clear();
    internalDrag = NO;
}
- (void)refreshTracks {
    scanRefresh = ScanRefresh::None;
    if (!library || closing) {
        return;
    }
    if (showingQueue) {
        [self refreshQueue];
    } else if (playlist) {
        auto selected = [self selectedPlaylist];
        if (selected && selected->kind == MC_PLAYLIST_SMART && rows.list && !rows.pending &&
            selectionIds.empty()) {
            for (auto index : [self selectedPositions]) {
                selectionIds.push_back(rows.list->Id(index));
            }
        }
        [rows openPlaylist:playlist inLibrary:*library];
    } else {
        if ([self resolvingFilters]) {
            return;
        }
        auto filter = [self filterExcept:-1];
        if (!filter) {
            [rows clear];
            [self trackResultsChanged];
            return;
        }
        api::TrackSearch query;
        query.filter = std::move(*filter);
        query.order = order;
        [rows search:query inLibrary:*library reversed:reverse];
    }
}
- (void)refreshQueue {
    if (dispatching) {
        pendingRefresh.QueueChanged();
    } else {
        [self refreshQueue:DataRefresh::Queue::Compare];
    }
}

- (void)refreshQueue:(DataRefresh::Queue)work {
    if (!playback || closing) {
        return;
    }
    try {
        auto next = [self playbackMatchesTab] ? playback->Queue() : std::nullopt;
        if (queue && next && rows.list && next->SameEntries(*queue)) {
            queue = std::move(next);
            if (work != DataRefresh::Queue::Compare) {
                [rows reloadMetadataWithSort:manualSort
                             includingTotals:work == DataRefresh::Queue::MetadataAndTotals];
            }
            tracks.needsDisplay = YES;
            return;
        }
        auto list = next ? next->Tracks() : api::TrackList{};
        queue = std::move(next);
        [rows showQueue:std::move(list)];
    } catch (const api::Error &error) {
        [self reportQueueError:error.Result()];
    }
}
- (void)reloadQueueMetadataForTab:(RemoteTab *)tab {
    /* a local queue can mix libraries. a server queue belongs to its controller alone. */
    if (playbackRemote && playbackRemote != tab) {
        return;
    }
    if (dispatching) {
        pendingRefresh.QueueMetadataChanged();
    } else if (showingQueue) {
        [self refreshQueue:DataRefresh::Queue::Metadata];
    }
}
- (QueueOrigin)queueOrigin:(size_t)index {
    try {
        if (!rows.list->Id(index)) {
            /* a server can supply display metadata without exposing a track reference. */
            return playbackRemote ? QueueOrigin{@""} : QueueOrigin{@"offline", true};
        }
        auto origin = rows.list->Ref(index).GetLibrary();
        auto state = origin.GetStatus();
        if (state.kind == MC_LIBRARY_LOCAL) {
            for (const auto &local : appkit::SavedLibraries().locals) {
                const auto found = localTabs.find(local.id);
                if (found != localTabs.end() && found->second.origin.SameLibrary(origin)) {
                    return { Text(local.name) };
                }
            }
            return { @"Local" };
        }
        bool offline = state.state != MC_LIBRARY_CONNECTED;
        NSString *label = [self serverName:origin] ?: (offline ? @"offline" : @"Remote");
        return {label, offline};
    } catch (const api::Error &) {
        return {@"offline", true};
    }
}
- (TrackRow)trackRow:(NSInteger)row {
    if (row < 0 || (size_t)row >= rows.count) {
        return {};
    }
    return {[rows trackAtRow:row], showingQueue ? [self queueOrigin:[rows sourceRow:row]] : QueueOrigin{}};
}
- (void)trackResultsChanged {
    spectrumView.hidden = !rows.count;
    if (!draggedPlaylist && dragCategory < 0) {
        internalDrag = NO;
    }
    [tracks deselectAll:nil];
    [tracks reloadData];
    [self libraryView].tracks.Restore(tracks);
    [rows updateViewport];
    if (manualSort && rows.count && (playlist || showingQueue)) {
        [rows sortBy:manualSort];
    } else {
        [self restoreSelection];
    }
}
- (void)trackOrderChangedPreservingSelection:(BOOL)preserve {
    if (!draggedPlaylist && dragCategory < 0) {
        internalDrag = NO;
    }
    [tracks reloadData];
    [rows updateViewport];
    if (!preserve) {
        [self restoreSelection];
    }
}
- (BOOL)isPlayingRow:(NSInteger)row inTable:(NSTableView *)table {
    if (!activeTrack || row < 0) {
        return NO;
    }
    if (table == tracks) {
        if (size_t(row) >= rows.count) {
            return NO;
        }
        size_t index = [rows sourceRow:row];
        if (showingQueue) {
            return queue && index == queue->CurrentIndex();
        }
        if (!activeTrack->Id() || rows.list->Id(index) != activeTrack->Id()) {
            return NO;
        }
        auto ref = playback->CurrentTrack();
        return ref && library && ref->GetLibrary().SameLibrary(*library);
    }

    NSUInteger pane = [panes indexOfObjectIdenticalTo:table];
    if (!row || pane >= categoryStates.size()) {
        return NO;
    }
    const auto &category = categoryStates[pane];
    const auto name = activeTrack->Value(category.field);
    size_t index = row - 1;
    auto page = category.pages.find(index / categoryPageSize * categoryPageSize);
    return !name.empty() && page != category.pages.end() &&
           index % categoryPageSize < page->second.entries.size() &&
           page->second.entries[index % categoryPageSize].value == name;
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)table {
    if (table == activityTable) {
        return activity.count;
    }
    if (table == sidebar) {
        return sourcePaneRows.size();
    }
    if (table == tracks) {
        return rows.count;
    }
    auto pane = [panes indexOfObjectIdenticalTo:table];
    return pane < categoryStates.size() ? categoryStates[pane].count + 1 : 0;
}
- (id)tableView:(NSTableView *)table objectValueForTableColumn:(NSTableColumn *)col row:(NSInteger)row {
    if (table == activityTable && row >= 0 && row < (NSInteger)activity.count) {
        return activity[row];
    }
    if (table == sidebar) {
        return sourcePaneRows.at(row).title;
    }
    if (table != tracks) {
        NSUInteger pane = [panes indexOfObjectIdenticalTo:table];
        if (pane >= categoryStates.size() || row < 0) {
            return @"";
        }
        if (!row) {
            return @[ @"All Genres", @"All Artists", @"All Albums" ][pane];
        }
        size_t index = row - 1, offset = index / categoryPageSize * categoryPageSize;
        auto &c = categoryStates[pane];
        auto it = c.pages.find(offset);
        if (it == c.pages.end()) {
            [self loadCategory:pane offset:offset refreshing:NO];
            return @"";
        }
        auto j = index - offset;
        if (j >= it->second.entries.size()) {
            return @"";
        }
        NSString *value = Text(it->second.entries[j].value);
        if (![value stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet].length) {
            return [NSString stringWithFormat:@"[unknown %@]", col.title.lowercaseString];
        }
        return value;
    }
    return [self trackRow:row].Value(col.identifier);
}
- (BOOL)resetFiltersFromCategory:(NSTableView *)table {
    if (closing || !library || ![panes containsObject:table]) {
        return NO;
    }
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(refresh) object:nil];
    search.stringValue = @"";
    bool filtered = !filterText.empty();
    auto &positions = [self libraryView];
    suppress = true;
    for (NSUInteger i = 0; i < panes.count; ++i) {
        auto &category = categoryStates[i];
        filtered = filtered || !category.selection.empty() || !category.nameFilter.empty();
        category.selection.clear();
        category.nameFilter.clear();
        [panes[i] deselectAll:nil];
        positions.categories[i].ScrollToTop(panes[i]);
    }
    [tracks deselectAll:nil];
    positions.tracks.ScrollToTop(tracks);
    suppress = false;

    /* clicking All again can reset the view without fetching the same rows. */
    if (filtered) {
        [self refresh];
    }
    return YES;
}
- (void)tableViewSelectionDidChange:(NSNotification *)note {
    if (suppress || closing || !library) {
        return;
    }
    NSTableView *table = note.object;
    if (table == sidebar) {
        NSInteger row = sidebar.selectedRow;
        if (row < 0 || ![self tableView:table shouldSelectRow:row]) {
            return;
        }
        restoringView = false;
        auto previousSource = source;
        manualSort = nil;
        selectionIds.clear();
        revealSavedPlaylist = false;
        bool leavingQueue = showingQueue && row != appkit::queueRow;
        showingQueue = row == appkit::queueRow;
        if (leavingQueue) {
            [self syncTabs];
        }
        tracks.sortDescriptors = @[];
        [tracks deselectAll:nil];
        playlist = 0;
        auto entry = sourcePaneRows.at(row);
        if (entry.kind == SourcePaneRow::Playlist) {
            playlist = entry.id;
            nestedPlaylist = entry.indented;
        } else if (entry.kind == SourcePaneRow::Source) {
            source = entry.id;
        } else {
            source.reset();
        }
        if (previousSource != source) {
            if (source) {
                library->SelectSources({*source});
            } else {
                library->ClearScope();
            }
            if (!activeRemote) {
                [self refreshSidebar];
            }
        }
        if (previousSource != source || entry.kind == SourcePaneRow::Source) {
            [self reloadSidebar];
        } else {
            [sidebar syncSelection];
        }
        for (auto &c : categoryStates) {
            c.selection.clear();
        }
        queue.reset();
        [self refresh];
    } else if (table == tracks) {
        if (tracks.selectedRow >= 0 && scanRefresh == ScanRefresh::All) {
            scanRefresh = ScanRefresh::Categories;
        }
    } else {
        auto i = [panes indexOfObjectIdenticalTo:table];
        if (i >= categoryStates.size()) {
            return;
        }
        if ([table isRowSelected:0]) {
            [self resetFiltersFromCategory:table];
            return;
        }

        auto &c = categoryStates[i];
        std::set<int64_t> keys;
        for (NSUInteger row = table.selectedRowIndexes.firstIndex; row != NSNotFound;
             row = [table.selectedRowIndexes indexGreaterThanIndex:row]) {
            size_t index = row - 1, offset = index / categoryPageSize * categoryPageSize;
            auto p = c.pages.find(offset);
            if (p != c.pages.end() && index - offset < p->second.entries.size()) {
                keys.insert(p->second.entries[index - offset].key);
            }
        }
        if (c.selection.empty() && !keys.empty()) {
            c.selectionOrder = 0;
            for (const auto &other : categoryStates) {
                if (!other.selection.empty()) {
                    c.selectionOrder = std::max(c.selectionOrder, other.selectionOrder + 1);
                }
            }
        }
        c.selection = std::move(keys);
        for (NSUInteger other = 0; other < categoryStates.size(); ++other) {
            if (other != i) {
                [self resetCategory:other];
            }
        }
        [self refreshTracks];
    }
}
- (void)tableView:(NSTableView *)table sortDescriptorsDidChange:(NSArray *)old {
    if (table != tracks || !library) {
        return;
    }
    NSSortDescriptor *sort = tracks.sortDescriptors.firstObject;
    if (showingQueue || playlist) {
        if (sort && [manualSort.key isEqual:sort.key] && !manualSort.ascending && sort.ascending) {
            tracks.sortDescriptors = @[];
            return;
        }
        manualSort = sort;
        [rows sortBy:sort];
        return;
    }
    if (!sort) {
        return;
    }
    NSDictionary *orders = @{
        @"#" : @(MC_TRACK_SEARCH_ALBUM),
        @"Title" : @(MC_TRACK_SEARCH_TITLE),
        @"Album" : @(MC_TRACK_SEARCH_ALBUM),
        @"Artist" : @(MC_TRACK_SEARCH_ARTIST),
        @"Time" : @(MC_TRACK_SEARCH_DURATION),
        @"Genre" : @(MC_TRACK_SEARCH_GENRE),
        @"Rating" : @(MC_TRACK_SEARCH_RATING_ASC)
    };
    order = static_cast<mc_track_search_order>([orders[sort.key] unsignedIntValue]);
    reverse = !sort.ascending;
    [self refreshTracks];
}
- (void)restoreSelection {
    NSMutableIndexSet *select = [NSMutableIndexSet indexSet];
    std::set<int64_t> wanted(selectionIds.begin(), selectionIds.end());
    if (queue || !wanted.empty()) {
        auto selected = [self selectedPlaylist];
        const bool manual = selected && selected->kind == MC_PLAYLIST_MANUAL;
        for (size_t i = 0; i < rows.count; ++i) {
            auto sourceIndex = [rows sourceRow:i];
            if ((showingQueue && queue && sourceIndex == queue->CurrentIndex()) ||
                (playlist &&
                 wanted.count(manual ? rows.list->PlaylistTrackId(sourceIndex) : rows.list->Id(sourceIndex)))) {
                [select addIndex:i];
            }
        }
        if (select.count) {
            [tracks selectRowIndexes:select byExtendingSelection:NO];
            [tracks scrollRowToVisible:select.firstIndex];
        }
    }
    selectionIds.clear();
}
- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)command {
    if (control != search) {
        return NO;
    }
    if (command == @selector(insertNewline:)) {
        return [search.window makeFirstResponder:sidebar];
    }
    if (command != @selector(cancelOperation:)) {
        return NO;
    }

    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(refresh) object:nil];
    auto origin = std::exchange(searchOrigin, std::nullopt);
    search.stringValue = @"";
    [search.window makeFirstResponder:sidebar];
    if (origin) {
        for (size_t i = 0; i < sourcePaneRows.size(); ++i) {
            if (sourcePaneRows[i].Key() == *origin) {
                [sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
                [sidebar scrollRowToVisible:i];
                return YES;
            }
        }
    }

    if (!filterText.empty()) {
        [self refresh];
    }
    return YES;
}
- (void)controlTextDidEndEditing:(NSNotification *)note {
    if (note.object == search) {
        searchOrigin.reset();
    }
}
- (void)controlTextDidChange:(NSNotification *)note {
    if (note.object != search) {
        return;
    }
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(refresh) object:nil];
    [self performSelector:@selector(refresh) withObject:nil afterDelay:searchDelay];
}
- (BOOL)showsSearchPrompt {
    return !search.bezeled && !search.stringValue.length;
}
- (void)prepareForSearch {
    if (library && !closing && (playlist || showingQueue)) {
        /* search temporarily switches to All tracks. remember the exact copy even if rows move. */
        if (auto entry = [self sidebarEntryAtRow:sidebar.selectedRow]) {
            searchOrigin = entry->Key();
        }
        [sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow] byExtendingSelection:NO];
        [sidebar scrollRowToVisible:appkit::allTracksRow];
    }
}
- (void)find:(id)sender {
    if (search.enabled) {
        [self prepareForSearch];
        [sidebar scrollRowToVisible:appkit::searchRow];
        [search.window makeFirstResponder:search];
    }
}
@end
