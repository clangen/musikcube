#import "Browser.h"

@interface Browser (PlaylistEditing)
- (void)commitPlaylistName:(NSString *)name;
@end

@implementation PlaylistEditor {
    __weak Browser *owner;
    NSTextField *field;
    id clickMonitor;
}

- (instancetype)initWithBrowser:(Browser *)browser
                     playlistID:(int64_t)playlistID
                          title:(NSString *)title
                         source:(std::optional<int32_t>)source {
    self = [super init];
    if (self) {
        owner = browser;
        _playlistID = playlistID;
        _source = source;
        field = [NSTextField textFieldWithString:title];
        field.placeholderString = @"Playlist name";
        field.delegate = self;
        field.autoresizingMask = NSViewWidthSizable;
    }
    return self;
}

- (void)beginIn:(NSTableView *)table {
    [table addSubview:field];
    [owner reloadSidebar];
    if (!field.superview) {
        return;
    }
    [field selectText:nil];
    __weak PlaylistEditor *weakSelf = self;
    clickMonitor =
        [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown
                                              handler:^NSEvent *(NSEvent *event) {
                                                  [weakSelf handleClick:event];
                                                  return event;
                                              }];
}

- (void)handleClick:(NSEvent *)event {
    /* removing a draft here can move the intended row before AppKit hit-tests it.
    let the sidebar capture the identity first and end editing on focus change. */
    NSView *table = field.superview;
    if (event.window != field.window ||
        !NSPointInRect([table convertPoint:event.locationInWindow fromView:nil], table.visibleRect)) {
        [owner cancelPlaylistEdit];
    }
}

- (void)end {
    if (clickMonitor) {
        [NSEvent removeMonitor:clickMonitor];
        clickMonitor = nil;
    }
    field.delegate = nil;
    [field abortEditing];
    [field removeFromSuperview];
}

- (void)positionIn:(NSTableView *)table row:(NSInteger)row {
    constexpr CGFloat horizontalInset = 4, verticalInset = 2;
    NSRect rect = NSInsetRect([table rectOfRow:row], horizontalInset, verticalInset);
    if (self.source) {
        rect.origin.x += appkit::playlistIndent;
        rect.size.width -= appkit::playlistIndent;
    }
    field.frame = rect;
    [table scrollRowToVisible:row];
}

- (void)controlTextDidEndEditing:(NSNotification *)note {
    [owner cancelPlaylistEdit];
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)command {
    if (command == @selector(cancelOperation:)) {
        [owner cancelPlaylistEdit];
        return YES;
    }
    if (command != @selector(insertNewline:)) {
        return NO;
    }
    NSString *name =
        [textView.string stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (name.length) {
        [owner commitPlaylistName:name];
    }
    return YES;
}
@end

@implementation PlaylistMenuItem
@end

@implementation Browser (Playlists)
- (BOOL)isCurrentLibrary:(uint64_t)generation {
    return !closing && library && generation == libraryGeneration;
}
- (BOOL)canWritePlaylists {
    return !closing && library && (libraryCapabilities & MC_LIBRARY_CAPABILITY_WRITE);
}
- (BOOL)canEditSmartPlaylists {
    return [self canWritePlaylists] && (libraryCapabilities & MC_LIBRARY_CAPABILITY_SMART_PLAYLISTS);
}
- (const api::PlaylistEntry *)selectedPlaylist {
    return [self playlistForAction:nil];
}
- (const api::PlaylistEntry *)playlistForAction:(id)sender {
    int64_t identity = playlist;
    if ([sender isKindOfClass:PlaylistMenuItem.class]) {
        PlaylistMenuItem *item = sender;
        if (![self isCurrentLibrary:item.generation]) {
            return nullptr;
        }
        identity = item.tag;
    }
    for (const auto &entry : playlists) {
        if (entry.id == identity) {
            return &entry;
        }
    }
    return nullptr;
}
- (BOOL)manualPlaylist {
    auto selected = [self selectedPlaylist];
    return selected && selected->kind == MC_PLAYLIST_MANUAL && [self canWritePlaylists];
}
- (NSMenu *)creationMenu:(NSButton *)button {
    NSMenu *menu = [NSMenu new];
    auto add = [&](NSString *title, SEL action) {
        NSMenuItem *item = [menu addItemWithTitle:title action:action keyEquivalent:@""];
        item.target = self;
        item.representedObject = @(libraryGeneration);
        item.tag = button.tag;
    };
    if ([self canWritePlaylists]) {
        add(@"New Playlist…", @selector(newPlaylist:));
    }
    if ([self canEditSmartPlaylists]) {
        add(@"New Smart Playlist…", @selector(newSmartPlaylist:));
    }
    return menu;
}
- (void)choosePlaylistType:(NSButton *)sender {
    if (![self canEditSmartPlaylists]) {
        [self newPlaylist:sender];
        return;
    }
    [[self creationMenu:sender] popUpMenuPositioningItem:nil
                                              atLocation:NSMakePoint(0, NSHeight(sender.bounds))
                                                  inView:sender];
}
- (BOOL)creationOwner:(std::optional<int32_t> &)owner sender:(id)sender {
    owner = source;
    if ([sender isKindOfClass:NSMenuItem.class]) {
        NSMenuItem *item = sender;
        if (!item.representedObject) {
            return YES;
        }
        if (![item.representedObject isEqual:@(libraryGeneration)]) {
            return NO;
        }
    } else if (![sender isKindOfClass:NSButton.class]) {
        return YES;
    }
    NSInteger tag = [sender tag];
    if (tag == sidebar.globalPlaylistAdd.tag) {
        owner.reset();
        return YES;
    }
    owner = (int32_t)tag;
    return std::any_of(sources.begin(), sources.end(), [&](const auto &entry) { return entry.id == tag; });
}
- (void)beginRules:(int64_t)identity owner:(std::optional<int32_t>)owner {
    if (![self canEditSmartPlaylists] || editing || smartEditor || window.attachedSheet) {
        return;
    }
    [self cancelPlaylistEdit];
    smartEditor = [[SmartPlaylistEditor alloc] initWithBrowser:self
                                                       context:*core
                                                       library:*library
                                                    generation:libraryGeneration
                                                       sources:sources
                                                    playlistID:identity
                                                        source:owner];
    [smartEditor beginIn:window];
}
- (void)newSmartPlaylist:(id)sender {
    std::optional<int32_t> owner;
    if ([self creationOwner:owner sender:sender]) {
        [self beginRules:0 owner:owner];
    }
}
- (void)editRules:(id)sender {
    auto entry = [self playlistForAction:sender];
    if (entry && entry->kind == MC_PLAYLIST_SMART) {
        [self beginRules:entry->id owner:entry->sourceId];
    }
}
- (void)endSmartEditor:(SmartPlaylistEditor *)editor {
    if (smartEditor == editor) {
        smartEditor = nil;
    }
}
- (void)openSavedPlaylist:(int64_t)identity owner:(std::optional<int32_t>)owner {
    const auto *previous = [self selectedPlaylist];
    bool keepCombined =
        previous && previous->id == identity && previous->sourceId == owner && !nestedPlaylist && !source;
    if (owner && !keepCombined) {
        [self libraryView].expanded.insert(*owner);
    }
    nestedPlaylist = owner.has_value() && !keepCombined;
    if (source != owner && !keepCombined) {
        if (owner) {
            library->SelectSources({*owner});
        } else {
            library->ClearScope();
        }
        source = owner;
        for (auto &category : categoryStates) {
            category.selection.clear();
            category.nameFilter.clear();
        }
    }
    if (playlist != identity) {
        [self clearTracks];
    }
    revealSavedPlaylist = true;
    playlist = identity;
    showingQueue = false;
    manualSort = nil;
    [self refreshPlaylists];
    [self refresh];
}
- (void)saveFixedCopy:(id)sender {
    auto entry = [self playlistForAction:sender];
    if (![self canWritePlaylists] || !entry || entry->id != playlist || entry->kind != MC_PLAYLIST_SMART ||
        editing || !rows.list || rows.pending || window.attachedSheet) {
        return;
    }
    const auto token = libraryGeneration;
    const auto snapshot = rows.generation;
    const auto identity = playlist;
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"Save as Regular Playlist";
    alert.informativeText = @"Create a manual playlist from the tracks in this result.";
    NSTextField *name = [NSTextField textFieldWithString:[Text(entry->name) stringByAppendingString:@" Copy"]];
    constexpr CGFloat copyNameWidth = 310;
    name.frame = NSMakeRect(0, 0, copyNameWidth, appkit::fieldHeight);
    name.accessibilityLabel = @"Playlist name";
    alert.accessoryView = name;
    alert.window.initialFirstResponder = name;
    Confirm(window, alert, @"Save", ^{
        if (![self isCurrentLibrary:token] || editing || playlist != identity || rows.generation != snapshot ||
            rows.pending || !rows.list || ![self canWritePlaylists]) {
            return;
        }
        NSString *title =
            [name.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
        if (!title.length) {
            [self presentError:@"Enter a playlist name."];
            return;
        }
        editing = YES;
        try {
            library->SavePlaylist(*core, 0, title.UTF8String, *rows.list,
                                  [self, token](mc_result r, int64_t saved, std::string_view) {
                                      editing = NO;
                                      if (![self isCurrentLibrary:token]) {
                                          return;
                                      }
                                      if (r == MC_OK) {
                                          [self openSavedPlaylist:saved owner:std::nullopt];
                                      } else {
                                          [self report:r];
                                      }
                                  });
        } catch (const api::Error &error) {
            editing = NO;
            [self report:error.Result()];
        }
    });
}
- (void)cancelPlaylistEdit {
    if (playlistEditor) {
        [playlistEditor end];
        playlistEditor = nil;
        if (!closing) {
            [self reloadSidebar];
        }
    }
}
- (void)commitPlaylistName:(NSString *)name {
    if (![self canWritePlaylists] || !playlistEditor || editing) {
        return;
    }
    auto idBefore = playlistEditor.playlistID;
    auto owner = playlistEditor.source;
    [self cancelPlaylistEdit];
    editing = YES;
    auto done = [self, idBefore, owner, title = std::string(name.UTF8String),
                 token = libraryGeneration](mc_result result, int64_t saved, std::string_view) {
        editing = NO;
        if (result != MC_OK || ![self isCurrentLibrary:token]) {
            [self report:result];
            return;
        }
        /* the next scoped read may omit the branch that was just edited. */
        if (!idBefore && owner) {
            [self libraryView].expanded.insert(*owner);
        }
        auto identity = idBefore ? idBefore : saved;
        auto found = std::find_if(playlists.begin(), playlists.end(),
                                  [identity](const auto &entry) { return entry.id == identity; });
        if (found != playlists.end()) {
            found->name = title;
        } else if (!idBefore) {
            playlists.push_back({saved, title, owner});
        }
        [self reloadSidebar];
        [self refreshPlaylists];
    };
    try {
        if (idBefore) {
            library->RenamePlaylist(*core, idBefore, name.UTF8String, std::move(done));
            return;
        }
        mc_playlist_create_options options = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
        options.name = name.UTF8String;
        if (owner) {
            options.ownership = MC_PLAYLIST_SOURCE;
            options.source_id = *owner;
        }
        auto completion = std::make_unique<api::PlaylistWriteCompletion>(std::move(done));
        library->CreatePlaylist(
            *core, options, {},
            [](mc_result r, int64_t identity, const mc_error *, void *data) {
                std::unique_ptr<api::PlaylistWriteCompletion> callback(
                    static_cast<api::PlaylistWriteCompletion *>(data));
                (*callback)(r, identity, {});
            },
            completion.get());
        completion.release();
    } catch (const api::Error &error) {
        editing = NO;
        [self report:error.Result()];
    }
}

- (void)newPlaylist:(id)sender {
    if (![self canWritePlaylists] || smartEditor || editing) {
        return;
    }
    std::optional<int32_t> owner;
    if (![self creationOwner:owner sender:sender]) {
        return;
    }
    [self cancelPlaylistEdit];
    playlistEditor = [[PlaylistEditor alloc] initWithBrowser:self playlistID:0 title:@"" source:owner];
    [playlistEditor beginIn:sidebar];
}

- (void)renamePlaylist:(id)sender {
    const auto *entry = [self playlistForAction:sender];
    if (![self canWritePlaylists] || smartEditor || editing || !entry) {
        return;
    }
    BOOL nested =
        [sender isKindOfClass:PlaylistMenuItem.class] ? ((PlaylistMenuItem *)sender).nested : nestedPlaylist;
    auto parent = nested ? entry->sourceId : std::nullopt;
    [self cancelPlaylistEdit];
    playlistEditor = [[PlaylistEditor alloc] initWithBrowser:self
                                                  playlistID:entry->id
                                                       title:Text(entry->name)
                                                      source:parent];
    [playlistEditor beginIn:sidebar];
}

- (void)deletePlaylist:(id)sender {
    const auto *entry = [self playlistForAction:sender];
    if (![self canWritePlaylists] || smartEditor || editing || !entry) {
        return;
    }
    [self cancelPlaylistEdit];
    auto token = libraryGeneration;
    auto idBefore = entry->id;
    NSString *name = Text(entry->name);
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"Delete Playlist?";
    alert.informativeText = name;
    Confirm(window, alert, @"OK", ^{
        if ([self isCurrentLibrary:token] && [self canWritePlaylists] && !editing &&
            std::any_of(playlists.begin(), playlists.end(),
                        [idBefore](const auto &item) { return item.id == idBefore; })) {
            editing = YES;
            try {
                library->DeletePlaylist(
                    *core, idBefore, [self, token, idBefore](mc_result r, int64_t, std::string_view) {
                        editing = NO;
                        if (r != MC_OK || ![self isCurrentLibrary:token]) {
                            [self report:r];
                            return;
                        }
                        playlists.erase(
                            std::remove_if(playlists.begin(), playlists.end(),
                                           [idBefore](const auto &item) { return item.id == idBefore; }),
                            playlists.end());
                        if (playlist == idBefore) {
                            playlist = 0;
                            [self clearTracks];
                            [self refresh];
                        }
                        [self reloadSidebar];
                        [self refreshPlaylists];
                    });
            } catch (const api::Error &error) {
                editing = NO;
                [self report:error.Result()];
            }
        }
    });
}
@end
