#import "LibraryTabs.h"
#include <shared/LocalDaemon.h>

namespace {
    constexpr CGFloat failureTitleSize = 16;
    constexpr CGFloat failureDetailSize = 13;
    constexpr CGFloat failureLineGap = 5;
}

@implementation Browser (LibraryTabs)

- (void)restoreLibraryTabs {
    remoteTabs = [NSMutableArray array];
    hiddenRemotes = [NSMutableArray array];
    const auto &saved = appkit::SavedLibraries();
    const auto selected = saved.selected;
    const bool useDaemon = musik::cube::daemon::Enabled(api::Settings(MC_SETTINGS_APPLICATION));
    if (useDaemon) {
        [self startLocalDaemon];
    }

    NSArray *checked = appkit::OpenRemoteIDs();
    for (NSDictionary *connection in appkit::RemoteConnections()) {
        if ([checked containsObject:connection[appkit::remoteKey::identifier]]) {
            const auto selection = [connection[appkit::remoteKey::identifier] intValue] == selected
                ? TabSelection::Immediate
                : TabSelection::Background;
            [self openConnection:connection selection:selection];
        }
    }
    if (selected != musik::cube::DefaultLocalLibrary && saved.IsLocal(selected)) {
        [self openLocal:selected];
    }
    [self updateLocalTabs];

    auto scan = [&](musik::cube::LibraryId id, const mc_local_library_options &options) {
        auto tab = localTabs.find(id);
        if (options.scan_on_startup && saved.IsOpen(id) && tab != localTabs.end()) {
            [self report:tab->second.origin.ScheduleScan(*core, MC_INDEXER_SCAN_ALL)];
        }
    };
    if (!useDaemon) {
        scan(musik::cube::DefaultLocalLibrary, saved.defaultLocal);
    }
    for (const auto &local : saved.locals) {
        scan(local.id, local.options);
    }
}

- (void)showConnectionMessage:(NSString *)title detail:(NSString *)detail {
    BOOL unavailable = title != nil;
    if (dockView.hidden != unavailable) {
        dockView.hidden = unavailable;
        connectionMessage.hidden = !unavailable;
        for (NSString *part in floating) {
            if ([part isEqual:@"player"]) {
                continue;
            }
            if (unavailable) {
                [floating[part] orderOut:nil];
            } else if (!hiddenToMenuBar) {
                [floating[part] orderFront:nil];
            }
        }
    }
    if (!unavailable) {
        return;
    }

    NSMutableAttributedString *text = [[NSMutableAttributedString alloc]
        initWithString:title
            attributes:@{
                NSFontAttributeName : [NSFont systemFontOfSize:failureTitleSize weight:NSFontWeightSemibold],
                NSForegroundColorAttributeName : ThemeColor(@"foreground")
            }];
    if (detail.length) {
        [text appendAttributedString:[[NSAttributedString alloc]
                                         initWithString:[@"\n" stringByAppendingString:detail]
                                             attributes:@{
                                                 NSFontAttributeName :
                                                     [NSFont systemFontOfSize:failureDetailSize],
                                                 NSForegroundColorAttributeName : NSColor.secondaryLabelColor
                                             }]];
    }
    NSMutableParagraphStyle *paragraph = [NSMutableParagraphStyle new];
    paragraph.alignment = NSTextAlignmentCenter;
    paragraph.paragraphSpacing = failureLineGap;
    [text addAttribute:NSParagraphStyleAttributeName value:paragraph range:NSMakeRange(0, text.length)];
    connectionMessage.attributedStringValue = text;
}

- (BOOL)playbackMatchesTab {
    RemoteTab *controller = activeRemote && [activeRemote->connection[appkit::remoteKey::controlPlayback] boolValue] ? activeRemote : nil;
    return playbackRemote == controller;
}

- (void)syncTabs {
    std::vector<LibraryTab> items{{appkit::defaultLocalTabID, @"Local"}};
    if (daemonTab) {
        items.front().title = daemonTab.title;
        items.front().kind = TabKind::LocalDaemon;
        items.front().offlineReason = daemonTab->failure;
    }
    NSInteger selected = 0;
    for (RemoteTab *tab in remoteTabs) {
        if (tab == activeRemote) {
            selected = items.size();
        }
        NSString *reason = nil;
        if (!tab->connecting && ![tab connected]) {
            reason = tab->failure ?: @"The server disconnected.";
        }
        NSString *name = tab.title;
        NSString *title = tab->connecting ? [name stringByAppendingString:@"…"] : name;
        const auto kind = [tab->connection[appkit::remoteKey::controlPlayback] boolValue] ? TabKind::RemoteControl : TabKind::RemoteStream;
        items.push_back({ tab->connection[appkit::remoteKey::identifier], title, reason, kind });
    }
    for (const auto &local : appkit::SavedLibraries().locals) {
        if (appkit::SavedLibraries().IsOpen(local.id)) {
            if (activeLocal == local.id) {
                selected = items.size();
            }
            items.push_back({ @(local.id).stringValue, Text(local.name) });
        }
    }
    [libraryBar displayTabs:items selected:selected];
    if (dispatching) {
        pendingRefresh.PlaybackChanged(false);
    } else {
        [self updateTransport];
    }

    /* streaming tabs share the local queue even while offline. a disconnected
    controller must show its connection error instead of that queue. */
    if (showingQueue && !playbackRemote && [self playbackMatchesTab]) {
        if (!library) {
            /* an offline streaming tab has no library refresh to load the local queue. */
            [self refreshQueue];
        }
        tracks.needsDisplay = YES;
        reconnectButton.hidden = YES;
        editConnectionButton.hidden = YES;
        [self showConnectionMessage:nil detail:nil];
        return;
    }
    reconnectButton.hidden = !items[selected].offlineReason;
    editConnectionButton.hidden = reconnectButton.hidden || activeRemote == daemonTab;
    if (items[selected].offlineReason) {
        NSString *title = [NSString stringWithFormat:@"%@ is disconnected", items[selected].title];
        [self showConnectionMessage:title detail:items[selected].offlineReason];
    } else if (activeRemote && activeRemote->connecting) {
        NSString *title = [NSString stringWithFormat:@"Connecting to %@…", activeRemote.title];
        [self showConnectionMessage:title detail:nil];
    } else {
        [self showConnectionMessage:nil detail:nil];
    }
}

- (LibraryView &)libraryView {
    return activeRemote ? activeRemote->view : localTabs.at(activeLocal).view;
}

- (const api::Library &)playlistLibrary {
    /* the tab's identity handle shares the session but never receives the browsing filter. */
    return activeRemote ? *activeRemote->origin : *library;
}

- (void)selectTab:(RemoteTab *)tab local:(musik::cube::LibraryId)identity {
    if (library) {
        auto &positions = [self libraryView];
        /* a rapid second switch can happen before the first tab's metadata arrives. */
        if (!restoringView && !showingQueue) {
            positions.savedSource = source;
            positions.savedPlaylist = playlist;
            positions.savedNested = nestedPlaylist;
        }
        positions.sources.Save(sidebar);
        for (NSUInteger i = 0; i < panes.count; ++i) {
            positions.categories[i].Save(panes[i]);
        }
        positions.tracks.Save(tracks);
    }
    activeRemote = tab;
    activeLocal = identity;
    const auto id = tab && tab != daemonTab ? [tab->connection[appkit::remoteKey::identifier] intValue] : identity;
    if (appkit::SavedLibraries().IsOpen(id)) {
        [self report:appkit::SelectLibrary(id)];
    }
}

- (void)defaultLocalLibrary:(id)sender {
    if (!core || closing) {
        return;
    }
    /* an explicit request reopens the tab. a temporary fallback during
    startup must not rewrite the user's tab order. */
    if (sender && !appkit::SavedLibraries().IsOpen(musik::cube::DefaultLocalLibrary)) {
        auto draft = appkit::SavedLibraries();
        draft.SetOpen(musik::cube::DefaultLocalLibrary, true);
        draft.selected = musik::cube::DefaultLocalLibrary;
        const auto result = appkit::SaveLibraries(draft);
        if (result != MC_OK) {
            [self report:result];
            return;
        }
    }
    if (daemonTab) {
        [self openTab:daemonTab selection:TabSelection::Immediate];
        return;
    }
    [self openLocal:musik::cube::DefaultLocalLibrary];
}

- (BOOL)selectUnavailableTab:(RemoteTab *)tab {
    if (![self useLocalPlayback]) {
        return NO;
    }
    [self selectTab:tab local:musik::cube::DefaultLocalLibrary];
    [self displayLibrary:std::nullopt];
    return YES;
}

- (LocalTab)localTab:(api::Library)origin identity:(musik::cube::LibraryId)identity {
    LocalTab tab { std::move(origin), {}, {} };
    if (!(tab.origin.GetStatus().capabilities & MC_LIBRARY_CAPABILITY_INDEX)) {
        return tab;
    }
    __weak Browser *owner = self;
    tab.indexerListener = tab.origin.RegisterIndexerListener(*core, [owner, identity](const mc_indexer_event &event) {
        [owner indexerEvent:event forLibrary:identity];
    });
    return tab;
}

- (void)indexerEvent:(const mc_indexer_event &)event forLibrary:(musik::cube::LibraryId)identity {
    if (closing) {
        return;
    }

    const bool running = event.type == MC_INDEXER_STARTED || event.type == MC_INDEXER_PROGRESS;
    if (!running && event.type != MC_INDEXER_FINISHED && event.type != MC_INDEXER_CANCELLED &&
        event.type != MC_INDEXER_FAILED)
    {
        return;
    }
    if (identity || !daemonTab) {
        NSString *key = identity ? @(identity).stringValue : appkit::defaultLocalTabID;
        [libraryBar setScanCount:running ? @(event.payload.updates) : nil forLibrary:key];
    }

    const bool active = !activeRemote && activeLocal == identity && [self canScanLibrary];
    if (!running) {
        pendingRefresh.ScanEnded(active);
    } else if (active && event.type == MC_INDEXER_PROGRESS) {
        pendingRefresh.ScanProgress();
    }

    if (event.type == MC_INDEXER_FAILED) {
        NSString *name = appkit::LocalLibraryName(identity);
        NSString *message = [NSString stringWithFormat:@"%@ · Scan failed. %@", name,
            Text(api::Error(event.payload.result).what())];
        if (active) {
            [self presentError:message];
        }
        else {
            [self record:message];
        }
    }
}

- (LocalTab)openLocalSource:(const musik::cube::SavedLocalLibrary &)saved {
    auto origin = saved.Open(*core);
    for (const auto &[identity, tab] : localTabs) {
        if (identity != saved.id && tab.origin.SameLibrary(origin)) {
            throw api::Error(MC_ERROR_INVALID_ARGUMENT);
        }
    }
    return [self localTab:std::move(origin) identity:saved.id];
}

- (const api::Library &)localSource:(musik::cube::LibraryId)identity {
    const auto found = localTabs.find(identity);
    if (found != localTabs.end()) {
        return found->second.origin;
    }

    for (const auto &saved : appkit::SavedLibraries().locals) {
        if (identity == saved.id) {
            auto tab = localTabs.emplace(identity, [self openLocalSource:saved]);
            return tab.first->second.origin;
        }
    }
    throw api::Error(MC_ERROR_NOT_FOUND);
}

- (void)selectFallbackExcluding:(RemoteTab *)outgoing {
    const auto &saved = appkit::SavedLibraries();
    if (!saved.IsOpen(musik::cube::DefaultLocalLibrary)) {
        for (auto identity : saved.order) {
            if (localTabs.count(identity)) {
                [self openLocal:identity];
                return;
            }
            for (RemoteTab *tab in remoteTabs) {
                if (tab != outgoing && [tab->connection[appkit::remoteKey::identifier] intValue] == identity) {
                    if (tab->disconnectedByUser) {
                        pendingRemote = nil;
                        [self selectUnavailableTab:tab];
                    }
                    else {
                        [self openTab:tab selection:TabSelection::Immediate];
                    }
                    return;
                }
            }
        }
    }
    /* failed or closed tabs cannot be the active view. keep a usable fallback. */
    [self defaultLocalLibrary:nil];
}

- (void)updateLocalTabs {
    const auto &saved = appkit::SavedLibraries();
    bool found = (activeRemote && activeRemote != daemonTab) || (!activeLocal && saved.IsOpen(musik::cube::DefaultLocalLibrary));
    for (const auto &local : saved.locals) {
        if (!saved.IsOpen(local.id)) {
            continue;
        }
        found |= activeLocal == local.id;
        /* registering each visible library restores queued tracks without selecting it. */
        try {
            [self localSource:local.id];
        }
        catch (const api::Error &error) {
            [self presentError:[NSString stringWithFormat:@"%@ · %@", Text(local.name), Text(error.what())]];
        }
    }
    if (!found) {
        [self selectFallbackExcluding:nil];
    }
    for (auto it = localTabs.begin(); it != localTabs.end();) {
        if (it->first != activeLocal && !saved.IsLocal(it->first)) {
            [self report:it->second.origin.CancelScan(*core)];
            it = localTabs.erase(it);
        }
        else {
            ++it;
        }
    }
    [self syncTabs];
    if (showingQueue && !playbackRemote && [self playbackMatchesTab] && [manualSort.key isEqual:@"Library"]) {
        [rows reapplySort:manualSort];
    }
    tracks.needsDisplay = YES;
}

- (void)openLocal:(musik::cube::LibraryId)identity {
    try {
        const auto &view = [self localSource:identity];
        pendingRemote = nil;
        if ([self useLocalPlayback]) {
            core->SetLibrary(view);
            [self selectTab:nil local:identity];
            [self displayLibrary:core->GetLibrary()];
        }
    }
    catch (const api::Error &error) {
        [self report:error.Result()];
    }
    [self syncTabs];
}

- (const musik::cube::SavedLocalLibrary *)localForTag:(NSInteger)tag {
    /* the strip reorders the labels but preserves their original tags. */
    NSInteger index = remoteTabs.count;
    for (const auto &local : appkit::SavedLibraries().locals) {
        if (appkit::SavedLibraries().IsOpen(local.id) && ++index == tag) {
            return &local;
        }
    }
    return nullptr;
}

- (void)chooseLibrary:(NSSegmentedControl *)sender {
    if (sender.selectedSegment < 0) {
        return;
    }
    NSInteger index = [sender tagForSegment:sender.selectedSegment];
    if (index == 0) {
        [self defaultLocalLibrary:sender];
    } else if (index > 0 && index <= (NSInteger)remoteTabs.count) {
        RemoteTab *tab = remoteTabs[index - 1];
        if (tab->disconnectedByUser) {
            pendingRemote = nil;
            [self selectUnavailableTab:tab];
            [self syncTabs];
            return;
        }
        [self openTab:tab selection:TabSelection::Immediate];
    }
    else if (auto local = [self localForTag:index]) {
        [self openLocal:local->id];
    }
}

- (BOOL)useLocalPlayback {
    if (playback->Status().destination == MC_PLAYBACK_DESTINATION_REMOTE) {
        auto result = core->ConfigurePlaybackDestination(MC_PLAYBACK_DESTINATION_LOCAL);
        if (result != MC_OK) {
            [self report:result];
            return NO;
        }
        queueRemoval = {};
    }
    playbackRemote = nil;
    return YES;
}

- (void)activateTab:(RemoteTab *)tab {
    if (pendingRemote == tab) {
        pendingRemote = nil;
    }
    try {
        auto view = tab->session->OpenLibrary();
        if ([tab->connection[appkit::remoteKey::controlPlayback] boolValue]) {
            auto result = core->ConfigurePlaybackDestination(view);
            if (result != MC_OK) {
                [self report:result];
                [self syncTabs];
                return;
            }
            if (playbackRemote != tab) {
                queueRemoval = {};
                playbackRemote = tab;
            }
        } else if (![self useLocalPlayback]) {
            [self syncTabs];
            return;
        }
        core->SetLibrary(view);
        [self selectTab:tab local:musik::cube::DefaultLocalLibrary];
        [self syncTabs];
        [self displayLibrary:core->GetLibrary()];
    } catch (const api::Error &error) {
        [self syncTabs];
        [self report:error.Result()];
    }
}

- (NSMenu *)menuForLibraryTab:(NSInteger)tag {
    const auto *local = [self localForTag:tag];
    if (tag == 0 || local) {
        NSMenu *menu = [NSMenu new];
        NSMenuItem *edit = [menu addItemWithTitle:@"Edit Library…" action:@selector(librarySettings:) keyEquivalent:@""];
        edit.target = self;
        edit.representedObject = @(local ? local->id : musik::cube::DefaultLocalLibrary);
        return menu;
    }
    if (tag < 1 || tag > (NSInteger)remoteTabs.count) {
        return nil;
    }
    return [self menuForRemoteTab:remoteTabs[tag - 1]];
}

- (void)hideTab:(RemoteTab *)tab {
    if (![self disconnectTab:tab]) {
        return;
    }
    if (tab == activeRemote) {
        [self selectFallbackExcluding:tab];
        if (activeRemote == tab) {
            return;
        }
    }
    [remoteTabs removeObjectIdenticalTo:tab];
    [hiddenRemotes addObject:tab];
    [self syncTabs];
}

- (void)removeTab:(RemoteTab *)tab {
    if (tab == activeRemote) {
        [self selectFallbackExcluding:tab];
        if (activeRemote == tab) {
            return;
        }
    }
    if (tab == playbackRemote && ![self useLocalPlayback]) {
        return;
    }
    if (tab == pendingRemote) {
        pendingRemote = nil;
        status.stringValue = @"";
    }
    [remoteTabs removeObjectIdenticalTo:tab];
    [tab close];
    [self syncTabs];
}

- (void)closeTab:(RemoteTab *)tab {
    auto draft = appkit::SavedLibraries();
    draft.SetOpen([tab->connection[appkit::remoteKey::identifier] intValue], false);
    const auto result = appkit::SaveLibraries(draft);
    if (result != MC_OK) {
        [self report:result];
        return;
    }
    [self hideTab:tab];
}

- (void)closeLibraryTab:(NSButton *)sender {
    if (auto local = [self localForTag:sender.tag]) {
        auto draft = appkit::SavedLibraries();
        draft.SetOpen(local->id, false);
        const auto result = appkit::SaveLibraries(draft);
        if (result == MC_OK) {
            [self updateLocalTabs];
        }
        else {
            [self report:result];
        }
        return;
    }
    if (sender.tag < 1 || sender.tag > (NSInteger)remoteTabs.count) {
        return;
    }
    RemoteTab *tab = remoteTabs[sender.tag - 1];
    NSAlert *alert = [NSAlert new];
    alert.messageText = [NSString stringWithFormat:@"Close “%@”?", tab.title];
    alert.informativeText = @"Closing this tab disconnects the server. You can reopen it from Remote Libraries.";
    [alert addButtonWithTitle:@"Close Tab"];
    [alert addButtonWithTitle:@"Cancel"];
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(alert.window);
#endif
    [alert beginSheetModalForWindow:window
                  completionHandler:^(NSModalResponse result) {
                      if (closing || ![remoteTabs containsObject:tab] || result != NSAlertFirstButtonReturn) {
                          return;
                      }
                      [self closeTab:tab];
                  }];
}
@end
