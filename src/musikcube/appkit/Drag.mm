#import "Browser.h"
#include <numeric>

namespace {
using appkit::categoryPageSize;
} // namespace

static NSPasteboardType const rowsType = @"io.musikcube.appkit.rows";
static void playlistCommand(NSMenu *menu, NSString *title, Browser *app, SEL action, uint64_t generation,
                            int64_t identity, BOOL nested = NO) {
    PlaylistMenuItem *entry = [[PlaylistMenuItem alloc] initWithTitle:title action:action keyEquivalent:@""];
    entry.target = app;
    entry.tag = identity;
    entry.generation = generation;
    entry.nested = nested;
    [menu addItem:entry];
}

static void menuEntry(NSMenu *m, NSString *title, Browser *app, SEL action, NSInteger tag = 0) {
    NSMenuItem *i = [m addItemWithTitle:title action:action keyEquivalent:@""];
    i.tag = tag;
    i.target = app;
}
@implementation Browser (Drag)
- (void)configureDragging {
    [self configureDocking];
    for (NSTableView *table in [@[ tracks, sidebar ] arrayByAddingObjectsFromArray:panes]) {
        [table registerForDraggedTypes:@[ rowsType ]];
        [table setDraggingSourceOperationMask:NSDragOperationMove | NSDragOperationCopy forLocal:YES];
    }
    trackMenu = [NSMenu new];
    trackMenu.delegate = self;
    tracks.menu = trackMenu;
    NSMenu *sideMenu = [NSMenu new];
    sideMenu.delegate = self;
    sidebar.menu = sideMenu;
}
- (std::vector<size_t>)selectedPositions {
    std::vector<size_t> positions;
    for (NSUInteger i = tracks.selectedRowIndexes.firstIndex; i != NSNotFound;
         i = [tracks.selectedRowIndexes indexGreaterThanIndex:i]) {
        positions.push_back([rows sourceRow:i]);
    }
    return positions;
}
- (BOOL)canQueue {
    if (!playback || !library || ![self playbackMatchesTab] || queueRemoval.Pending() || closing) {
        return NO;
    }
    try {
        auto target = playback->Status();
        return target.availability == MC_PLAYBACK_READY &&
               (target.destination == MC_PLAYBACK_DESTINATION_LOCAL ||
                (playbackRemote && playbackRemote == activeRemote));
    } catch (const api::Error &) {
        return NO;
    }
}
- (void)clearQueue:(NSMenuItem *)sender {
    if (!showingQueue || !queue || queueRemoval.Pending()) {
        return;
    }
    try {
        auto latest = playback->Queue();
        if (sender.tag != (NSInteger)rows.generation || !latest || !latest->SameEntries(*queue)) {
            [self reportQueueError:MC_ERROR_STALE_SNAPSHOT];
            return;
        }
        [self reportQueueError:playback->ClearQueue()];
    } catch (const api::Error &error) {
        [self reportQueueError:error.Result()];
    }
}
- (api::TrackSearchCompletion)queueCompletion {
    return [self, ticket = libraryGeneration](mc_result result, api::TrackList found, std::string_view detail) {
        if (![self isCurrentLibrary:ticket]) {
            return;
        }
        if (result != MC_OK) {
            if (result != MC_ERROR_CANCELLED && !detail.empty()) {
                [self presentError:Text(detail)];
            } else {
                [self report:result];
            }
        } else if (![self canQueue]) {
            [self presentError:@"Playback is unavailable. Try adding the tracks again."];
        } else if (found.Size()) {
            [self reportQueueError:playback->InsertResult(found, MC_PLAYBACK_TRACK_APPEND)];
        }
    };
}
- (BOOL)enqueuePlaylist:(int64_t)identity {
    if (![self canQueue]) {
        return NO;
    }
    try {
        library->OpenPlaylist(*core, identity, [self queueCompletion]);
        return YES;
    } catch (const api::Error &error) {
        [self report:error.Result()];
        return NO;
    }
}
- (void)queuePlaylist:(NSMenuItem *)sender {
    if (auto entry = [self playlistForAction:sender]) {
        [self enqueuePlaylist:entry->id];
    }
}
- (void)menuNeedsUpdate:(NSMenu *)menu {
    [menu removeAllItems];
    if (menu != trackMenu) {
        NSInteger row = sidebar.clickedRow >= 0 ? sidebar.clickedRow : sidebar.selectedRow;
        const auto *item = [self sidebarEntryAtRow:row];
        if (!item || !library) {
            return;
        }
        if (item->kind == SourcePaneRow::Queue) {
            if (!showingQueue) {
                [sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
            }
            if (queue && queue->Size() && !queueRemoval.Pending()) {
                menuEntry(menu, @"Clear Queue", self, @selector(clearQueue:), rows.generation);
            }
            return;
        }
        if (item->kind == SourcePaneRow::Source ||
            (item->kind == SourcePaneRow::Heading && item->index == appkit::playlistHeading))
        {
            NSButton *add = item->kind == SourcePaneRow::Source
                ? [sidebar addButtonForSource:item->id]
                : sidebar.globalPlaylistAdd;
            for (NSMenuItem *command in [self creationMenu:add].itemArray) {
                [menu addItem:[command copy]];
            }
            return;
        }
        auto index = [self playlistIndexAtRow:row];
        if (index < 0) {
            return;
        }
        const auto &target = playlists[index];
        auto command = [&](NSString *title, SEL action) {
            playlistCommand(menu, title, self, action, libraryGeneration, target.id, item->indented);
        };
        if ([self canQueue]) {
            command(@"Add to Queue", @selector(queuePlaylist:));
        }
        if (![self canWritePlaylists]) {
            return;
        }
        if (target.kind == MC_PLAYLIST_SMART) {
            if ([self canEditSmartPlaylists]) {
                command(@"Edit Rules…", @selector(editRules:));
            }
            if (playlist == target.id) {
                command(@"Save as Regular Playlist…", @selector(saveFixedCopy:));
            }
        }
        command(@"Rename Playlist…", @selector(renamePlaylist:));
        command(@"Delete Playlist…", @selector(deletePlaylist:));
        return;
    }
    if (tracks.clickedRow >= 0 && ![tracks isRowSelected:tracks.clickedRow]) {
        [tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:tracks.clickedRow] byExtendingSelection:NO];
    }
    bool available = true;
    if (showingQueue) {
        for (NSUInteger i = tracks.selectedRowIndexes.firstIndex; i != NSNotFound;
             i = [tracks.selectedRowIndexes indexGreaterThanIndex:i]) {
            if ([self trackRow:i].Unavailable()) {
                available = false;
                break;
            }
        }
    }
    if (available) {
        menuEntry(menu, @"Play", self, @selector(playSelection:));
    }
    if (available && [self canQueue]) {
        menuEntry(menu, @"Play Next", self, @selector(queueSelection:), MC_PLAYBACK_TRACK_PLAY_NEXT);
        menuEntry(menu, @"Add to Queue", self, @selector(queueSelection:), MC_PLAYBACK_TRACK_APPEND);
    }
    if (available && [self canWritePlaylists]) {
        auto entry = [menu addItemWithTitle:@"Add to Playlist" action:nil keyEquivalent:@""];
        entry.submenu = [NSMenu new];
        auto positions = [self selectedPositions];
        for (auto &p : playlists) {
            if (![self accepts:p positions:positions]) {
                continue;
            }
            playlistCommand(entry.submenu, Text(p.name), self, @selector(addSelection:), libraryGeneration, p.id);
        }
        if (!entry.submenu.numberOfItems) {
            [menu removeItem:entry];
        }
        auto rating = [menu addItemWithTitle:@"Rating" action:nil keyEquivalent:@""];
        rating.submenu = [NSMenu new];
        for (int i = 0; i <= MC_TRACK_RATING_MAX; ++i) {
            menuEntry(rating.submenu,
                      i ? [@"" stringByPaddingToLength:i withString:@"★" startingAtIndex:0] : @"Unrated", self,
                      @selector(rate:), i);
        }
    }
    if ([self manualPlaylist] || (showingQueue && !queueRemoval.Pending())) {
        menuEntry(menu, @"Remove Selected Rows", self, @selector(removeRows:));
    }
}
- (void)playSelection:(id)sender {
    [self playRow:MAX(0, tracks.selectedRow)];
}
- (void)playRow:(NSInteger)row {
    if (![self playbackMatchesTab] || rows.pending || row < 0 || (size_t)row >= rows.count) {
        return;
    }
    NSInteger i = [rows sourceRow:row];
    if (showingQueue) {
        if (queue) {
            [self reportQueueError:[self trackRow:row].Unavailable() ? MC_ERROR_NOT_FOUND
                                                                     : playback->PlayQueueEntry(*queue, i)];
        }
        return;
    }
    if (!rows.reversed) {
        [self reportQueueError:playback->Play(*rows.list, i)];
        return;
    }
    try {
        std::vector<size_t> positions(rows.count);
        std::iota(positions.rbegin(), positions.rend(), size_t{0});
        auto sorted = rows.list->CopyRows(positions.data(), positions.size());
        [self reportQueueError:playback->Play(sorted, row)];
    } catch (const api::Error &error) {
        [self reportQueueError:error.Result()];
    }
}
- (BOOL)queuePositions:(const std::vector<size_t> &)positions action:(mc_playback_track_action)action {
    if (!rows.list || rows.pending || positions.empty() || ![self canQueue]) {
        return NO;
    }
    try {
        if (showingQueue) {
            auto latest = playback->Queue();
            if (!queue || !latest || !queue->SameEntries(*latest)) {
                [self reportQueueError:MC_ERROR_STALE_SNAPSHOT];
                return NO;
            }
        }
        auto selected = rows.list->CopyRows(positions.data(), positions.size());
        auto result = playback->InsertResult(selected, action);
        [self reportQueueError:result];
        return result == MC_OK;
    } catch (const api::Error &error) {
        [self reportQueueError:error.Result()];
        return NO;
    }
}
- (void)queueSelection:(NSMenuItem *)sender {
    [self queuePositions:[self selectedPositions] action:(mc_playback_track_action)sender.tag];
}
- (void)setRating:(NSInteger)value sourceRow:(size_t)index {
    if (![self canWritePlaylists]) {
        return;
    }
    try {
        auto ref = rows.list->Ref(index);
        auto origin = ref.GetLibrary();
        if (showingQueue) {
            auto state = origin.GetStatus();
            if (state.state != MC_LIBRARY_CONNECTED || !(state.capabilities & MC_LIBRARY_CAPABILITY_WRITE)) {
                [self presentError:@"The track’s library is unavailable or read-only."];
                return;
            }
        }
        const bool current = origin.SameLibrary(*library);
        ref.SetRating(*core, value, [self, current, ticket = libraryGeneration, destination = playbackRemote](
            mc_result r, std::string_view) {
            if (closing) {
                return;
            }
            if (r == MC_OK) {
                if (current && ticket == libraryGeneration) {
                    pendingRefresh.RatingChanged();
                }
                /* local playback survives a switch between browsing tabs. */
                if (destination == playbackRemote) {
                    pendingRefresh.QueueMetadataChanged();
                }
            }
            [self report:r];
        });
    } catch (const api::Error &error) {
        [self report:error.Result()];
    }
}
- (void)clickRating:(NSInteger)slot row:(NSInteger)row {
    if (!rows.list || rows.pending || row < 0 || size_t(row) >= rows.count) {
        return;
    }
    size_t index = [rows sourceRow:row];
    auto track = [self trackRow:row];
    if (track.item && !track.Unavailable()) {
        [self setRating:track.item->Rating().value_or(0) == slot ? 0 : slot sourceRow:index];
    }
}
- (void)rate:(NSMenuItem *)sender {
    if (!rows.list || rows.pending) {
        return;
    }
    for (auto i : [self selectedPositions]) {
        [self setRating:sender.tag sourceRow:i];
    }
}
- (api::PlaylistWriteCompletion)playlistWriteTo:(int64_t)target {
    return [self, ticket = libraryGeneration, target](mc_result result, int64_t, std::string_view) {
        editing = NO;
        if (result != MC_OK) {
            if ([self isCurrentLibrary:ticket] && playlist == target) {
                selectionIds.clear();
            }
            [self report:result];
        } else if ([self isCurrentLibrary:ticket]) {
            pendingRefresh.PlaylistContentsChanged(target);
        }
    };
}
- (void)removeRows:(id)sender {
    if (!rows.list || editing || rows.pending) {
        return;
    }
    auto positions = [self selectedPositions];
    if (positions.empty()) {
        return;
    }
    if ([self manualPlaylist]) {
        editing = YES;
        library->RemovePlaylistRows(*core, playlist, positions, [self playlistWriteTo:playlist]);
    } else if (showingQueue && queue) {
        try {
            [self reportQueueError:queueRemoval.Start(*playback, *queue, std::move(positions))];
        } catch (const api::Error &error) {
            queueRemoval = {};
            [self reportQueueError:error.Result()];
        }
    }
}
- (BOOL)accepts:(const api::PlaylistEntry &)target positions:(const std::vector<size_t> &)positions {
    if (target.kind != MC_PLAYLIST_MANUAL || ![self canWritePlaylists] || rows.pending || positions.empty() ||
        !rows.list || editing) {
        return NO;
    }
    for (auto i : positions) {
        try {
            if (i >= rows.count || !rows.list->Id(i)) {
                return NO;
            }
            if (showingQueue) {
                auto origin = rows.list->Ref(i).GetLibrary();
                if (!origin.SameLibrary(*library) || origin.GetStatus().state != MC_LIBRARY_CONNECTED) {
                    return NO;
                }
            }
        } catch (const api::Error &) {
            return NO;
        }
        if (target.sourceId && ![rows sourceRow:i belongsTo:*target.sourceId]) {
            return NO;
        }
    }
    return YES;
}
- (void)append:(const std::vector<size_t> &)positions to:(const api::PlaylistEntry &)target {
    if (![self accepts:target positions:positions]) {
        return;
    }
    try {
        auto selected = rows.list->CopyRows(positions.data(), positions.size());
        library->AppendTracksToPlaylist(*core, target.id, selected, [self playlistWriteTo:target.id]);
        editing = YES;
    } catch (const api::Error &error) {
        [self report:error.Result()];
    }
}
- (void)addSelection:(NSMenuItem *)sender {
    if (const auto *entry = [self playlistForAction:sender]) {
        [self append:[self selectedPositions] to:*entry];
    }
}
- (id<NSPasteboardWriting>)tableView:(NSTableView *)table pasteboardWriterForRow:(NSInteger)row {
    if (editing || row < 0 || (table == tracks && (rows.pending || (size_t)row >= rows.count)) ||
        (table != tracks && table != sidebar && row == 0))
    {
        return nil;
    }
    int64_t identity = row;
    if (table == sidebar) {
        auto index = [self playlistIndexAtRow:row];
        if (index < 0) {
            return nil;
        }
        identity = playlists[index].id;
    }
    NSPasteboardItem *payload = [NSPasteboardItem new];
    [payload setString:@(identity).stringValue forType:rowsType];
    return payload;
}
- (void)tableView:(NSTableView *)table
     draggingSession:(NSDraggingSession *)session
    willBeginAtPoint:(NSPoint)point
       forRowIndexes:(NSIndexSet *)indexes {
    NSMutableArray *selected = [NSMutableArray array];
    [indexes enumerateIndexesUsingBlock:^(NSUInteger row, BOOL *stop) {
        [selected addObject:@(row)];
    }];
    dragRows = selected;
    draggedPlaylist = 0;
    dragCategory = -1;
    if (table == sidebar) {
        /* the row can move between writing the pasteboard and starting the drag. */
        draggedPlaylist = [session.draggingPasteboard stringForType:rowsType].longLongValue;
        if (!draggedPlaylist) {
            return;
        }
    } else if (table != tracks) {
        dragCategory = [panes indexOfObjectIdenticalTo:table];
    }
    internalDrag = YES;
}
- (void)tableView:(NSTableView *)table
    draggingSession:(NSDraggingSession *)session
       endedAtPoint:(NSPoint)point
          operation:(NSDragOperation)op {
    self.queueDropTarget = NO;
    internalDrag = NO;
    dragRows = nil;
    draggedPlaylist = 0;
}
- (NSDragOperation)tableView:(NSTableView *)table
                validateDrop:(id<NSDraggingInfo>)info
                 proposedRow:(NSInteger)row
       proposedDropOperation:(NSTableViewDropOperation)operation {
    if (!internalDrag || !dragRows.count || editing || row < 0 ||
        (!draggedPlaylist && dragCategory < 0 &&
         (rows.pending || dragRows.lastObject.unsignedIntegerValue >= rows.count)) ||
        ![info.draggingPasteboard availableTypeFromArray:@[ rowsType ]]) {
        self.queueDropTarget = NO;
        return NSDragOperationNone;
    }
    if (draggedPlaylist && std::none_of(playlists.begin(), playlists.end(), [self](const auto &entry) {
            return entry.id == draggedPlaylist;
        }))
    {
        self.queueDropTarget = NO;
        return NSDragOperationNone;
    }
    self.queueDropTarget =
        table == sidebar && row == appkit::queueRow && (draggedPlaylist || !showingQueue) && [self canQueue];
    if (self.queueDropTarget) {
        [table setDropRow:row dropOperation:NSTableViewDropOn];
        return NSDragOperationCopy;
    }
    if (draggedPlaylist) {
        return NSDragOperationNone;
    }
    if (table == sidebar) {
        NSInteger i = [self playlistIndexAtRow:row];
        if (i < 0 || i >= (NSInteger)playlists.size()) {
            return NSDragOperationNone;
        }
        const auto &target = playlists[i];
        if (target.kind != MC_PLAYLIST_MANUAL || ![self canWritePlaylists]) {
            return NSDragOperationNone;
        }
        if (dragCategory >= 0) {
            if (target.sourceId && target.sourceId != source) {
                return NSDragOperationNone;
            }
        } else {
            std::vector<size_t> positions;
            for (NSNumber *n in dragRows) {
                positions.push_back([rows sourceRow:n.integerValue]);
            }
            if (![self accepts:target positions:positions]) {
                return NSDragOperationNone;
            }
        }
        [table setDropRow:row dropOperation:NSTableViewDropOn];
        return NSDragOperationCopy;
    }
    if (table == tracks && dragCategory < 0 && (size_t)row <= rows.count && !manualSort && !rows.sorting &&
        ([self manualPlaylist] ||
         (showingQueue && queue && !queueRemoval.Pending() && (!playbackRemote || dragRows.count == 1)))) {
        [table setDropRow:row dropOperation:NSTableViewDropAbove];
        return NSDragOperationMove;
    }
    return NSDragOperationNone;
}
- (BOOL)moveQueueRows:(const std::vector<size_t> &)positions before:(size_t)row {
    /* pack each side toward the drop gap. moving the nearest rows first
    leaves every remaining source index unchanged, including duplicates. */
    size_t left = std::lower_bound(positions.begin(), positions.end(), row) - positions.begin();
    size_t start = row - left;
    try {
        auto current = playback->Queue();
        if (!current || !current->SameEntries(*queue)) {
            [self reportQueueError:MC_ERROR_STALE_SNAPSHOT];
            return NO;
        }
        for (size_t n = 0; n < positions.size(); ++n) {
            size_t i = n < left ? left - n - 1 : n;
            if (positions[i] == start + i) {
                continue;
            }
            auto result = playback->Move(*current, positions[i], start + i);
            if (result != MC_OK) {
                [self reportQueueError:result];
                return NO;
            }
            /* only local queues publish a revision before Move returns. */
            if (n + 1 < positions.size()) {
                current = playback->Queue();
                if (!current || current->Size() != queue->Size()) {
                    [self reportQueueError:MC_ERROR_STALE_SNAPSHOT];
                    return NO;
                }
            }
        }
        if (!playbackRemote) {
            [self refreshQueue];
            [tracks selectRowIndexes:[NSIndexSet
                                         indexSetWithIndexesInRange:NSMakeRange(start, positions.size())]
                byExtendingSelection:NO];
        }
        return YES;
    } catch (const api::Error &error) {
        [self reportQueueError:error.Result()];
        return NO;
    }
}
- (BOOL)tableView:(NSTableView *)table
       acceptDrop:(id<NSDraggingInfo>)info
              row:(NSInteger)row
    dropOperation:(NSTableViewDropOperation)operation {
    if ([self tableView:table validateDrop:info proposedRow:row
            proposedDropOperation:operation] == NSDragOperationNone) {
        return NO;
    }
    bool toQueue = table == sidebar && row == appkit::queueRow;
    if (draggedPlaylist) {
        return [self enqueuePlaylist:draggedPlaylist];
    }
    if (table == sidebar && dragCategory >= 0) {
        auto dest = toQueue ? 0 : playlists[[self playlistIndexAtRow:row]].id;
        auto ticket = libraryGeneration;
        auto &c = categoryStates[dragCategory];
        api::TrackSearch query;
        auto filter = [self filterExcept:dragCategory];
        if (!filter || filter->selections.size() + dragRows.count > MC_LIBRARY_FILTER_MAX_SELECTIONS) {
            [self presentError:@"Could not add those tracks. Try a more specific category filter."];
            return NO;
        }
        query.filter = std::move(*filter);
        query.order = order;
        for (NSNumber *n in dragRows) {
            size_t j = n.unsignedIntegerValue - 1;
            auto page = c.pages.find(j / categoryPageSize * categoryPageSize);
            if (page == c.pages.end() || j % categoryPageSize >= page->second.entries.size()) {
                [self presentError:@"The category changed. Select it again."];
                return NO;
            }
            query.filter.selections.push_back({c.field, page->second.entries[j % categoryPageSize].key});
        }
        if (toQueue) {
            try {
                library->OpenTrackSearch(*core, query, [self queueCompletion]);
                return YES;
            } catch (const api::Error &error) {
                [self report:error.Result()];
                return NO;
            }
        }
        editing = YES;
        library->OpenTrackSearch(
            *core, query, [self, ticket, dest](mc_result r, api::TrackList found, std::string_view) {
                if (![self isCurrentLibrary:ticket]) {
                    editing = NO;
                    return;
                }
                if (r != MC_OK || ![self canWritePlaylists] ||
                    std::none_of(playlists.begin(), playlists.end(), [dest](const auto &entry) {
                        return entry.id == dest && entry.kind == MC_PLAYLIST_MANUAL;
                    })) {
                    editing = NO;
                    [self report:r];
                    return;
                }
                library->AppendTracksToPlaylist(*core, dest, found, [self playlistWriteTo:dest]);
            });
    } else {
        std::vector<size_t> positions;
        for (NSNumber *n in dragRows) {
            positions.push_back([rows sourceRow:n.integerValue]);
        }
        if (toQueue) {
            return [self queuePositions:positions action:MC_PLAYBACK_TRACK_APPEND];
        }
        if (table == sidebar) {
            [self append:positions to:playlists[[self playlistIndexAtRow:row]]];
        } else if ([self manualPlaylist]) {
            selectionIds.clear();
            for (auto i : positions) {
                selectionIds.push_back(rows.list->PlaylistTrackId(i));
            }
            editing = YES;
            library->MovePlaylistRows(
                *core, playlist, positions, (size_t)row < rows.count ? [rows sourceRow:row] : row,
                [self playlistWriteTo:playlist]);
        } else if (queue) {
            return [self moveQueueRows:positions before:row];
        }
    }
    return YES;
}
@end
