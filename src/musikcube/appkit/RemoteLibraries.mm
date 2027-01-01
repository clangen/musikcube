#import "LibraryTabs.h"
#import "LibraryEditor.h"
#include <shared/LocalDaemon.h>

namespace localDaemon = musik::cube::daemon;

namespace {
void addItem(NSPopUpButton *button, NSString *title, NSInteger tag) {
    [button addItemWithTitle:title];
    button.lastItem.tag = tag;
}

constexpr NSInteger defaultBitrateKbps = 128;
constexpr NSInteger bitratesKbps[] = {64, 96, defaultBitrateKbps, 192, 196, 256, 320};
constexpr NSSize initialEditorSize = {616, 304};
constexpr CGFloat listWidth = 190;
constexpr CGFloat portWidth = 75, connectionFieldWidth = 270;
constexpr CGFloat topMargin = 16, bottomMargin = 18;
constexpr CGFloat sectionSpacing = 14, formSpacing = 18, buttonSpacing = 10;
NSString *const invalidEndpoint = @"Enter a host and ports from 1 to 65535.";
NSString *const duplicateName = @"Connection names must be unique.";
NSString *const saveFailed = @"Could not save connections. Try again.";
NSString *const staleSettings = @"Remote libraries changed. Restart before editing.";
NSString *const passwordNotice = @"Passwords are saved as plain text.";
constexpr CGFloat headingSize = 15, applyWidth = 80;
}

static NSArray<NSDictionary *> *connections() { return appkit::RemoteConnections(); }

static NSArray<NSString *> *checkedConnections() { return appkit::OpenRemoteIDs(); }

static BOOL validPort(NSString *value) {
    return [value rangeOfCharacterFromSet:NSCharacterSet.decimalDigitCharacterSet.invertedSet].location ==
               NSNotFound &&
           value.integerValue >= 1 && value.integerValue <= UINT16_MAX;
}

static NSString *connectionName(NSDictionary *connection) {
    NSString *name = appkit::TrimLibraryField(connection[appkit::remoteKey::name]);
    return name.length ? name : appkit::TrimLibraryField(connection[appkit::remoteKey::host]);
}

static BOOL sameEndpoint(NSDictionary *a, NSDictionary *b) {
    return a && b &&
           [appkit::TrimLibraryField(a[appkit::remoteKey::host]) caseInsensitiveCompare:appkit::TrimLibraryField(b[appkit::remoteKey::host])] == NSOrderedSame &&
           [a[appkit::remoteKey::websocketPort] isEqual:b[appkit::remoteKey::websocketPort]] && [a[appkit::remoteKey::httpPort] isEqual:b[appkit::remoteKey::httpPort]] && [a[appkit::remoteKey::tls] isEqual:b[appkit::remoteKey::tls]];
}

static BOOL sameTranscoder(NSDictionary *a, NSDictionary *b) {
    NSInteger mode = [a[appkit::remoteKey::transcode] integerValue];
    return mode == [b[appkit::remoteKey::transcode] integerValue] &&
           (mode == MC_REMOTE_TRANSCODE_ORIGINAL ||
            ([a[appkit::remoteKey::format] integerValue] == [b[appkit::remoteKey::format] integerValue] &&
             [a[appkit::remoteKey::bitrate] integerValue] == [b[appkit::remoteKey::bitrate] integerValue]));
}

static NSDictionary *connectionWithID(NSArray<NSDictionary *> *remotes, NSString *key) {
    for (NSDictionary *connection in remotes) {
        if ([connection[appkit::remoteKey::identifier] isEqual:key]) {
            return connection;
        }
    }
    return nil;
}

@implementation RemoteTab
- (NSString *)title {
    return connectionName(connection);
}

- (BOOL)connected {
    return session && session->State() == MC_REMOTE_CONNECTED;
}

- (void)close {
    listener.UnregisterListener();
    origin.reset();
    session.reset();
}
@end

/* editing a row and checking it are independent. only Apply changes the live sessions. */
@interface RemoteLibraryEditor : NSPanel <NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate> {
    NSMutableArray<NSDictionary *> *remotes;
    musik::cube::LibraryId nextId;
    NSMutableSet<NSString *> *checked;
    NSTableView *list;
    NSTextField *name, *host, *password, *ws, *http, *message;
    NSButton *tls, *server, *remove, *apply;
    NSPopUpButton *transcode, *bitrate, *format;
}

- (instancetype)initWithSelection:(NSString *)key error:(NSString *)error create:(BOOL)create;
@property(nonatomic, readonly) NSArray<NSDictionary *> *remotes;
@property(nonatomic, readonly) NSSet<NSString *> *checked;
@end

@implementation RemoteLibraryEditor
- (NSArray<NSDictionary *> *)remotes {
    return remotes;
}

- (NSSet<NSString *> *)checked {
    return checked;
}

- (NSTextField *)field:(NSString *)key label:(NSString *)label {
    NSTextField *field =
        [key isEqual:appkit::remoteKey::password] ? [NSSecureTextField new] : [NSTextField textFieldWithString:@""];
    field.identifier = key;
    field.delegate = self;
    [field setAccessibilityLabel:label];
    return field;
}

- (instancetype)initWithSelection:(NSString *)key error:(NSString *)error create:(BOOL)create {
    self = [super initWithContentRect:NSRect{NSZeroPoint, initialEditorSize}
                            styleMask:NSWindowStyleMaskTitled
                              backing:NSBackingStoreBuffered
                                defer:NO];
    if (!self) {
        return nil;
    }
    self.title = @"Remote Libraries";
    self.releasedWhenClosed = NO;
    remotes = [connections() mutableCopy];
    nextId = appkit::SavedLibraries().NextId();
    checked = [NSMutableSet setWithArray:checkedConnections()];

    list = [NSTableView new];
    appkit::ConfigureLibraryTabList(list, @"connections", @"Remote libraries");
    NSScrollView *scroll = appkit::LibraryListPane(list, listWidth, 0);
    list.dataSource = self;
    list.delegate = self;

    NSButton *add = [NSButton buttonWithTitle:@"New" target:self action:@selector(addConnection:)];
    remove = [NSButton buttonWithTitle:@"Remove…" target:self action:@selector(removeConnection:)];
    add.identifier = @"new";
    remove.identifier = @"remove";
    NSStackView *actions = [NSStackView stackViewWithViews:@[ add, remove ]];

    /* keep both connection actions inside the list column when their titles grow. */
    const auto widthForList = std::max(scroll.fittingSize.width, actions.fittingSize.width);
    [scroll.widthAnchor constraintEqualToConstant:widthForList].active = YES;

    name = [self field:appkit::remoteKey::name label:@"Connection name"];
    name.placeholderString = @"Defaults to host";
    host = [self field:appkit::remoteKey::host label:@"Host"];
    password = [self field:appkit::remoteKey::password label:@"Password"];
    password.placeholderString = @"Optional";
    ws = [self field:appkit::remoteKey::websocketPort label:@"WebSocket port"];
    http = [self field:appkit::remoteKey::httpPort label:@"Audio port"];
    tls = [NSButton checkboxWithTitle:@"Use TLS" target:self action:@selector(fieldsChanged:)];
    server = [NSButton checkboxWithTitle:@"Control playback on server"
                                  target:self
                                  action:@selector(fieldsChanged:)];
    tls.identifier = appkit::remoteKey::tls;
    server.identifier = appkit::remoteKey::controlPlayback;
    NSStackView *ports = [NSStackView stackViewWithViews:@[ ws, SettingsLabel(@"Audio"), http ]];
    [ws.widthAnchor constraintEqualToConstant:portWidth].active = YES;
    [http.widthAnchor constraintEqualToAnchor:ws.widthAnchor].active = YES;

    auto popup = [&](NSString *key, NSString *label) {
        NSPopUpButton *button = [NSPopUpButton new];
        button.identifier = key;
        [button setAccessibilityLabel:label];
        button.target = self;
        button.action = @selector(fieldsChanged:);
        return button;
    };
    transcode = popup(appkit::remoteKey::transcode, @"Streaming mode");
    addItem(transcode, @"Original", MC_REMOTE_TRANSCODE_ORIGINAL);
    addItem(transcode, @"Transcode unrecognized formats", MC_REMOTE_TRANSCODE_UNRECOGNIZED);
    addItem(transcode, @"Always transcode", MC_REMOTE_TRANSCODE_ALWAYS);

    format = popup(appkit::remoteKey::format, @"Transcoding format");
    addItem(format, @"MP3", MC_REMOTE_TRANSCODER_MP3);
    addItem(format, @"Opus", MC_REMOTE_TRANSCODER_OPUS);
    addItem(format, @"Ogg Vorbis", MC_REMOTE_TRANSCODER_OGG);
    addItem(format, @"FLAC (lossless)", MC_REMOTE_TRANSCODER_FLAC);
    addItem(format, @"AAC", MC_REMOTE_TRANSCODER_AAC);
    bitrate = popup(appkit::remoteKey::bitrate, @"Transcoding bitrate");
    for (NSInteger rate : bitratesKbps) {
        addItem(bitrate, [NSString stringWithFormat:@"%ld kbps", (long)rate], rate);
    }
    NSStackView *encoding = [NSStackView stackViewWithViews:@[ format, bitrate ]];
    NSGridView *form = SettingsGrid(@[
        @[ SettingsLabel(@"Name"), name ], @[ SettingsLabel(@"Host"), host ],
        @[ SettingsLabel(@"Password"), password ], @[ SettingsLabel(@"WebSocket"), ports ],
        @[ SettingsLabel(@"Streaming"), transcode ], @[ SettingsLabel(@"Encoder"), encoding ],
        @[ NSGridCell.emptyContentView, tls ], @[ NSGridCell.emptyContentView, server ]
    ]);
    CGFloat fieldWidth = std::max(connectionFieldWidth, transcode.intrinsicContentSize.width);
    for (NSView *v in @[ name, host, password, transcode ]) {
        [v.widthAnchor constraintEqualToConstant:fieldWidth].active = YES;
    }

    NSTextField *heading = [NSTextField labelWithString:self.title];
    heading.font = [NSFont boldSystemFontOfSize:headingSize];

    message = [NSTextField wrappingLabelWithString:@""];
    message.identifier = @"message";
    message.font = [NSFont systemFontOfSize:appkit::secondaryFontSize];

    NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelOperation:)];
    cancel.identifier = @"cancel";
    cancel.keyEquivalent = @"\e";
    apply = [NSButton buttonWithTitle:@"Apply" target:self action:@selector(applyChanges:)];
    apply.identifier = @"apply";
    apply.keyEquivalent = @"\r";
    [apply.widthAnchor constraintGreaterThanOrEqualToConstant:applyWidth].active = YES;
    NSStackView *buttons = [NSStackView stackViewWithViews:@[ cancel, apply ]];

    /* keep the sheet steady while editing. leave room for every validation
    message, and wrap server errors using the full space between the buttons. */
    CGFloat messageWidth = 0;
    for (NSString *text in @[ invalidEndpoint, duplicateName, passwordNotice, saveFailed, staleSettings ]) {
        message.stringValue = text;
        messageWidth = std::max(messageWidth, message.intrinsicContentSize.width);
    }
    message.stringValue = @"";
    CGFloat buttonWidth = actions.fittingSize.width + buttons.fittingSize.width + 2 * buttonSpacing;
    CGFloat formWidth = scroll.fittingSize.width + formSpacing + form.fittingSize.width;
    CGFloat width = std::max({formWidth, heading.intrinsicContentSize.width, buttonWidth + messageWidth});
    message.preferredMaxLayoutWidth = width - buttonWidth;
    [message.widthAnchor constraintEqualToConstant:message.preferredMaxLayoutWidth].active = YES;
    NSStackView *footer = [NSStackView stackViewWithViews:@[ actions, message, buttons ]];
    footer.spacing = buttonSpacing;
    footer.alignment = NSLayoutAttributeCenterY;

    NSView *content = self.contentView;
    for (NSView *view in @[ heading, scroll, form, footer ]) {
        view.translatesAutoresizingMaskIntoConstraints = NO;
        [content addSubview:view];
    }
    [NSLayoutConstraint activateConstraints:@[
        [heading.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:appkit::panelMargin],
        [heading.topAnchor constraintEqualToAnchor:content.topAnchor constant:topMargin],
        [scroll.leadingAnchor constraintEqualToAnchor:heading.leadingAnchor],
        [scroll.topAnchor constraintEqualToAnchor:heading.bottomAnchor constant:sectionSpacing],
        [form.topAnchor constraintEqualToAnchor:scroll.topAnchor],
        [form.leadingAnchor constraintEqualToAnchor:scroll.trailingAnchor constant:formSpacing],
        [scroll.bottomAnchor constraintEqualToAnchor:form.bottomAnchor],
        [footer.leadingAnchor constraintEqualToAnchor:scroll.leadingAnchor],
        [footer.topAnchor constraintEqualToAnchor:scroll.bottomAnchor constant:sectionSpacing]
    ]];
    [list reloadData];
    if (create || !remotes.count) {
        [self addConnection:nil];
    } else {
        NSInteger row = [remotes indexOfObject:connectionWithID(remotes, key)];
        [self selectRow:row == NSNotFound ? 0 : row];
    }
    if (error.length) {
        message.stringValue = error;
        message.toolTip = error;
        message.textColor = NSColor.systemRedColor;
    }
    [self layoutIfNeeded];
    [self setContentSize:NSMakeSize(width + 2 * appkit::panelMargin,
                                    NSHeight(content.bounds) - NSMinY(footer.frame) + bottomMargin)];
    return self;
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)table {
    return remotes.count;
}

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)row {
    NSDictionary *connection = remotes[row];
    NSString *title = connectionName(connection);
    if ([column.identifier isEqual:appkit::tabCheckboxColumn]) {
        NSButton *box = [NSButton checkboxWithTitle:@"" target:self action:@selector(toggleConnection:)];
        box.state = [checked containsObject:connection[appkit::remoteKey::identifier]];
        box.tag = row;
        [box setAccessibilityLabel:[@"Connect to " stringByAppendingString:title]];
        return box;
    }
    return appkit::LibraryLabelCell(title, NSLineBreakByTruncatingTail);
}

- (void)toggleConnection:(NSButton *)box {
    NSString *key = remotes[box.tag][appkit::remoteKey::identifier];
    if (box.state) {
        [checked addObject:key];
    } else {
        [checked removeObject:key];
    }
    [self selectRow:box.tag];
}

- (void)selectRow:(NSInteger)row {
    [list selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
    [list scrollRowToVisible:row];
    [self loadFields];
}

- (void)tableViewSelectionDidChange:(NSNotification *)note {
    [self loadFields];
}

- (void)loadFields {
    NSInteger row = list.selectedRow;
    NSDictionary *connection = row >= 0 && row < (NSInteger)remotes.count ? remotes[row] : nil;
    for (NSTextField *field in @[ name, host, password, ws, http ]) {
        field.enabled = connection != nil;
        field.stringValue = connection[field.identifier] ?: @"";
    }
    tls.state = [connection[appkit::remoteKey::tls] boolValue];
    server.state = [connection[appkit::remoteKey::controlPlayback] boolValue];
    tls.enabled = server.enabled = remove.enabled = connection != nil;
    NSInteger rate = [connection[appkit::remoteKey::bitrate] integerValue];
    if (rate > 0 && [bitrate indexOfItemWithTag:rate] == -1) {
        addItem(bitrate, [NSString stringWithFormat:@"%ld kbps", (long)rate], rate);
    }
    for (NSPopUpButton *popup in @[ transcode, format, bitrate ]) {
        if (![popup selectItemWithTag:[connection[popup.identifier] integerValue]]) {
            [popup selectItemWithTag:popup == bitrate ? defaultBitrateKbps : 0];
        }
    }
    [self validateConnections];
}

- (void)controlTextDidChange:(NSNotification *)note {
    [self fieldsChanged:note.object];
}

- (void)fieldsChanged:(id)sender {
    NSInteger row = list.selectedRow;
    if (row < 0) {
        return;
    }
    NSDictionary *old = remotes[row];
    NSMutableDictionary *draft = [old mutableCopy];
    for (NSTextField *field in @[ name, host, password, ws, http ]) {
        draft[field.identifier] = field.stringValue;
    }
    draft[appkit::remoteKey::tls] = @(tls.state == NSControlStateValueOn);
    draft[appkit::remoteKey::controlPlayback] = @(server.state == NSControlStateValueOn);
    draft[appkit::remoteKey::transcode] = @(transcode.selectedTag);
    draft[appkit::remoteKey::bitrate] = @(bitrate.selectedTag);
    draft[appkit::remoteKey::format] = @(format.selectedTag);
    /* a saved password belongs to the original endpoint only. */
    if (!sameEndpoint(old, draft)) {
        draft[appkit::remoteKey::allowUntrusted] = @NO;
        NSDictionary *stored = connectionWithID(connections(), draft[appkit::remoteKey::identifier]);
        if (stored) {
            password.stringValue = sameEndpoint(stored, draft) ? stored[appkit::remoteKey::password] : @"";
            draft[appkit::remoteKey::password] = password.stringValue;
        }
    }
    remotes[row] = draft;
    if (sender == name || sender == host) {
        NSTableCellView *cell = [list viewAtColumn:1 row:row makeIfNecessary:NO];
        cell.textField.stringValue = connectionName(draft);
        cell.textField.toolTip = cell.textField.stringValue;
        NSButton *box = [list viewAtColumn:0 row:row makeIfNecessary:NO];
        [box setAccessibilityLabel:[@"Connect to " stringByAppendingString:cell.textField.stringValue ?: @""]];
    }
    [self validateConnections];
}

- (void)validateConnections {
    transcode.enabled = server.enabled && server.state == NSControlStateValueOff;
    format.enabled = transcode.enabled && transcode.selectedTag != MC_REMOTE_TRANSCODE_ORIGINAL;
    bitrate.hidden = format.selectedTag == MC_REMOTE_TRANSCODER_FLAC;
    bitrate.enabled = format.enabled && !bitrate.hidden;
    NSString *error = nil;
    NSMutableSet *names = [NSMutableSet setWithObject:@"local"];
    for (const auto &local : appkit::SavedLibraries().locals) {
        [names addObject:Text(local.name).lowercaseString];
    }
    for (const auto &stored : appkit::SavedLibraries().remotes) {
        if (stored.connectLocal) {
            [names addObject:Text(stored.Title()).lowercaseString];
        }
    }
    for (NSDictionary *connection in remotes) {
        NSString *title = connectionName(connection).lowercaseString;
        if (!appkit::TrimLibraryField(connection[appkit::remoteKey::host]).length || !validPort(connection[appkit::remoteKey::websocketPort]) ||
            !validPort(connection[appkit::remoteKey::httpPort]))
        {
            error = invalidEndpoint;
            break;
        }
        if ([names containsObject:title]) {
            error = duplicateName;
            break;
        }
        [names addObject:title];
    }
    apply.enabled = !error;
    message.textColor = error ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
    message.stringValue = error ?: passwordNotice;
    message.toolTip = message.stringValue;
}

- (void)addConnection:(id)sender {
    if (nextId == INT32_MAX) {
        message.stringValue = @"No more libraries can be added.";
        return;
    }
    NSString *key = @(nextId++).stringValue;
    [remotes addObject:@{
        appkit::remoteKey::identifier : key,
        appkit::remoteKey::name : @"",
        appkit::remoteKey::host : @"localhost",
        appkit::remoteKey::password : @"",
        appkit::remoteKey::websocketPort : @(MC_REMOTE_DEFAULT_WEBSOCKET_PORT).stringValue,
        appkit::remoteKey::httpPort : @(MC_REMOTE_DEFAULT_HTTP_PORT).stringValue,
        appkit::remoteKey::tls : @NO,
        appkit::remoteKey::controlPlayback : @NO
    }];
    [checked addObject:key];
    [list reloadData];
    [self selectRow:remotes.count - 1];
    self.initialFirstResponder = name;
    [self makeFirstResponder:name];
}

- (void)removeConnection:(id)sender {
    NSInteger row = list.selectedRow;
    if (row < 0) {
        return;
    }
    NSAlert *alert = [NSAlert new];
    alert.messageText = [NSString stringWithFormat:@"Remove “%@”?", connectionName(remotes[row])];
    alert.informativeText = @"Apply to remove this connection and its password from this Mac.";
    Confirm(self, alert, @"Remove", ^{
        [checked removeObject:remotes[row][appkit::remoteKey::identifier]];
        [remotes removeObjectAtIndex:row];
        [list reloadData];
        if (remotes.count) {
            [self selectRow:MIN(row, (NSInteger)remotes.count - 1)];
        } else {
            [self loadFields];
        }
    });
}

- (void)cancelOperation:(id)sender {
    [self.sheetParent endSheet:self returnCode:NSModalResponseCancel];
}

- (void)applyChanges:(id)sender {
    [self makeFirstResponder:nil];
    [self validateConnections];
    if (!apply.enabled) {
        return;
    }
    for (NSUInteger i = 0; i < remotes.count; ++i) {
        NSMutableDictionary *saved = [remotes[i] mutableCopy];
        saved[appkit::remoteKey::name] = appkit::TrimLibraryField(saved[appkit::remoteKey::name]);
        saved[appkit::remoteKey::host] = appkit::TrimLibraryField(saved[appkit::remoteKey::host]);
        remotes[i] = saved;
    }
    const auto result = appkit::SaveConnections(remotes, checked.allObjects);
    if (result != MC_OK) {
        message.textColor = NSColor.systemRedColor;
        message.stringValue = result == MC_ERROR_STALE_SNAPSHOT ? staleSettings : saveFailed;
        message.toolTip = message.stringValue;
        return;
    }
    [self.sheetParent endSheet:self returnCode:NSModalResponseOK];
}
@end

@implementation Browser (RemoteLibraries)
- (void)startLocalDaemon {
    api::Settings settings(MC_SETTINGS_APPLICATION);
    const auto result = localDaemon::Start(*core, settings, appkit::RuntimeDirectory());
    if (result != MC_OK && !localDaemon::Enabled(settings)) {
        [self presentError:@"Could not start musikcubed. Check that it is installed and the local server is enabled."];
        return;
    }
    if (playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL) {
        [self report:playback->Control(MC_PLAYBACK_STOP)];
    }

    /* the daemon replaces the local tab. keep it out of the editable connection list. */
    daemonTab = [RemoteTab new];
    const auto server = localDaemon::Connection(*core);
    daemonTab->connection = @{
        appkit::remoteKey::name : @"Local (daemon)",
        appkit::remoteKey::host : Text(server.host),
        appkit::remoteKey::password : Text(server.password),
        appkit::remoteKey::websocketPort : @(server.websocketPort).stringValue,
        appkit::remoteKey::httpPort : @(server.httpPort).stringValue,
        appkit::remoteKey::controlPlayback : @YES,
    };
    if (result == MC_OK) {
        [self openTab:daemonTab selection:TabSelection::Immediate];
    } else {
        [self selectUnavailableTab:daemonTab];
        [self connectionFailed:daemonTab message:@"Could not start musikcubed."];
    }
}

- (void)toggleLocalDaemon:(id)sender {
    if (!daemonTab) {
        [self startLocalDaemon];
        return;
    }
    api::Settings settings(MC_SETTINGS_APPLICATION);
    /* after a failed launch there may be no executable to run with --stop. */
    if (!daemonTab->session) {
        settings.SetBool(localDaemon::modeKey, false);
    } else if (localDaemon::Stop(*core, settings, appkit::RuntimeDirectory()) != MC_OK) {
        [self presentError:@"Could not stop musikcubed. Check the daemon executable and try again."];
        return;
    }
    RemoteTab *previous = daemonTab;
    daemonTab = nil;
    [self defaultLocalLibrary:sender];
    [previous close];
    [self report:settings.Save()];
    [self report:api::ApplyPluginSettings(*core, localDaemon::PluginGuid)];
}

- (void)shutdownRemoteLibraries {
    pendingRemote = activeRemote = playbackRemote = nil;
    [daemonTab close];
    daemonTab = nil;
    for (RemoteTab *tab in remoteTabs) {
        [tab close];
    }
    [remoteTabs removeAllObjects];
    for (RemoteTab *tab in hiddenRemotes) {
        [tab close];
    }
    [hiddenRemotes removeAllObjects];
}

- (NSString *)serverName:(const api::Library &)origin {
    if (daemonTab && daemonTab->origin && daemonTab->origin->SameLibrary(origin)) {
        return daemonTab.title;
    }
    for (NSArray *tabs in @[ remoteTabs, hiddenRemotes ]) {
        for (RemoteTab *tab in tabs) {
            if (tab->origin && tab->origin->SameLibrary(origin)) {
                return tab.title;
            }
        }
    }
    return nil;
}

- (RemoteTab *)tabForConnection:(NSDictionary *)connection {
    for (RemoteTab *tab in remoteTabs) {
        if ([tab->connection[appkit::remoteKey::identifier] isEqual:connection[appkit::remoteKey::identifier]]) {
            return tab;
        }
    }
    return nil;
}

- (void)newRemoteLibrary:(id)sender {
    [self showRemoteLibrariesForTab:nil create:YES];
}

- (void)showRemoteLibraries:(id)sender {
    RemoteTab *selection = activeRemote == daemonTab ? nil : activeRemote;
    if (!selection) {
        for (RemoteTab *tab in remoteTabs) {
            if (tab->failure) {
                selection = tab;
                break;
            }
        }
    }
    [self showRemoteLibrariesForTab:selection create:NO];
}

- (void)showRemoteLibrariesForTab:(RemoteTab *)selection create:(BOOL)create {
    if (!core || closing || window.attachedSheet || (selection && ![remoteTabs containsObject:selection])) {
        return;
    }
    RemoteLibraryEditor *editor =
        [[RemoteLibraryEditor alloc] initWithSelection:selection ? selection->connection[appkit::remoteKey::identifier] : nil
                                                error:selection ? selection->failure : nil
                                               create:create];
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(editor);
#endif
    [window beginSheet:editor
        completionHandler:^(NSModalResponse result) {
            if (result == NSModalResponseOK && !closing) {
                [self applyConnections:editor.remotes checked:editor.checked];
            }
        }];
}

- (void)updatePlaybackForTab:(RemoteTab *)tab connection:(NSDictionary *)updated {
    BOOL changed = [tab->connection[appkit::remoteKey::controlPlayback] boolValue] != [updated[appkit::remoteKey::controlPlayback] boolValue];
    tab->connection = updated;
    if (changed && tab == activeRemote && [tab connected]) {
        [self activateTab:tab];
    }
}

- (void)applyConnections:(NSArray<NSDictionary *> *)remotes checked:(NSSet<NSString *> *)checked {
    /* Closed tabs keep a disconnected session so rechecking the same server
       can restore its queued tracks. */
    NSMutableSet *reopened = [NSMutableSet set];
    for (RemoteTab *tab in [hiddenRemotes copy]) {
        NSString *key = tab->connection[appkit::remoteKey::identifier];
        NSDictionary *updated = connectionWithID(remotes, key);
        if (!updated || !sameEndpoint(tab->connection, updated) ||
            ![tab->connection[appkit::remoteKey::password] isEqual:updated[appkit::remoteKey::password]] ||
            !sameTranscoder(tab->connection, updated)) {
            if (tab == playbackRemote && ![self useLocalPlayback]) {
                return;
            }
            [hiddenRemotes removeObjectIdenticalTo:tab];
            [tab close];
        } else if (![checked containsObject:key]) {
            tab->connection = updated;
        } else {
            [hiddenRemotes removeObjectIdenticalTo:tab];
            [remoteTabs addObject:tab];
            [reopened addObject:key];
        }
    }
    /* changed credentials or endpoints need a fresh connection. */
    for (RemoteTab *tab in [remoteTabs copy]) {
        NSString *key = tab->connection[appkit::remoteKey::identifier];
        NSDictionary *updated = connectionWithID(remotes, key);
        if (!updated || !sameEndpoint(tab->connection, updated) ||
            ![tab->connection[appkit::remoteKey::password] isEqual:updated[appkit::remoteKey::password]]) {
            [self removeTab:tab];
            if ([remoteTabs containsObject:tab]) {
                return;
            }
        } else if (![checked containsObject:key]) {
            [self hideTab:tab];
            if ([remoteTabs containsObject:tab]) {
                return;
            }
        }
    }

    for (NSUInteger i = 0; i < remoteTabs.count; ++i) {
        RemoteTab *tab = remoteTabs[i];
        NSDictionary *updated = connectionWithID(remotes, tab->connection[appkit::remoteKey::identifier]);
        if (!sameTranscoder(tab->connection, updated)) {
            /* the session copies its encoding options. replace it in place so a background
            edit can't take focus or redirect playback. old callbacks check tab identity. */
            if (tab == playbackRemote && ![self useLocalPlayback]) {
                return;
            }
            RemoteTab *replacement = [RemoteTab new];
            replacement->connection = updated;
            remoteTabs[i] = replacement;
            TabSelection selection = TabSelection::Background;
            if (tab == activeRemote) {
                selection = TabSelection::Immediate;
            } else if (tab == pendingRemote) {
                selection = TabSelection::WhenConnected;
            }
            [self openConnection:updated selection:selection];
            replacement->view = tab->view;
            [tab close];
            continue;
        }
        [self updatePlaybackForTab:tab connection:updated];
    }
    [self syncTabs];
    for (NSDictionary *connection in remotes) {
        if ([checked containsObject:connection[appkit::remoteKey::identifier]]) {
            RemoteTab *tab = [self tabForConnection:connection];
            if (!tab || [reopened containsObject:connection[appkit::remoteKey::identifier]] ||
                (!tab->disconnectedByUser && !tab->connecting && ![tab connected])) {
                [self openConnection:connection selection:TabSelection::WhenConnected];
            }
        }
    }
}

- (void)reconnect:(id)sender {
    if (activeRemote && !activeRemote->connecting && ![activeRemote connected]) {
        [self openTab:activeRemote selection:TabSelection::Immediate];
    }
}

- (BOOL)disconnectTab:(RemoteTab *)tab {
    if (tab->disconnectedByUser) {
        return YES;
    }
    if (tab == playbackRemote && ![self useLocalPlayback]) {
        return NO;
    }
    if (tab->session) {
        auto result = tab->session->Disconnect();
        if (result != MC_OK) {
            [self report:result];
            return NO;
        }
    }
    ++tab->attempt;
    tab->connecting = NO;
    tab->disconnectedByUser = YES;
    tab->failure = @"Reconnect to browse this library.";
    if (tab == pendingRemote) {
        pendingRemote = nil;
        status.stringValue = @"";
    }
    [self reloadQueueMetadataForTab:tab];
    return YES;
}

- (NSMenu *)menuForRemoteTab:(RemoteTab *)tab {
    BOOL online = tab->connecting || [tab connected];
    NSMenu *menu = [NSMenu new];
    [menu addItemWithTitle:online ? @"Disconnect" : @"Reconnect"
                    action:online ? @selector(disconnectLibrary:) : @selector(reconnectLibrary:)
             keyEquivalent:@""];
    NSString *mode =
        [tab->connection[appkit::remoteKey::controlPlayback] boolValue] ? @"Stream to this computer" : @"Control playback on the server";
    [menu addItemWithTitle:mode action:@selector(toggleServerPlayback:) keyEquivalent:@""];
    [menu addItemWithTitle:@"Edit Connection…" action:@selector(editConnection:) keyEquivalent:@""];
    for (NSMenuItem *item in menu.itemArray) {
        item.target = self;
        item.representedObject = tab;
    }
    return menu;
}

- (void)toggleServerPlayback:(NSMenuItem *)sender {
    RemoteTab *tab = sender.representedObject;
    if (closing || ![remoteTabs containsObject:tab]) {
        return;
    }
    NSMutableArray *remotes = [connections() mutableCopy];
    NSDictionary *saved = connectionWithID(remotes, tab->connection[appkit::remoteKey::identifier]);
    if (!saved) {
        return;
    }
    NSMutableDictionary *updated = [saved mutableCopy];
    updated[appkit::remoteKey::controlPlayback] = @(![saved[appkit::remoteKey::controlPlayback] boolValue]);
    [remotes replaceObjectAtIndex:[remotes indexOfObject:saved] withObject:updated];
    const auto result = appkit::SaveConnections(remotes, checkedConnections());
    if (result != MC_OK) {
        [self report:result];
        return;
    }
    [self updatePlaybackForTab:tab connection:updated];
    [self syncTabs];
}

- (void)editConnection:(NSMenuItem *)sender {
    [self showRemoteLibrariesForTab:sender.representedObject create:NO];
}

- (void)disconnectLibrary:(NSMenuItem *)sender {
    RemoteTab *tab = sender.representedObject;
    if (closing || ![remoteTabs containsObject:tab] || ![self disconnectTab:tab]) {
        return;
    }
    if (tab == activeRemote) {
        [self displayLibrary:std::nullopt];
    }
    [self syncTabs];
}

- (void)reconnectLibrary:(NSMenuItem *)sender {
    RemoteTab *tab = sender.representedObject;
    if (!closing && [remoteTabs containsObject:tab] && !tab->connecting && ![tab connected]) {
        [self openTab:tab
                   selection:tab == activeRemote ? TabSelection::Immediate : TabSelection::Background];
    }
}

- (void)connectionFailed:(RemoteTab *)tab message:(NSString *)message {
    tab->connecting = NO;
    tab->failure = message;
    [self reloadQueueMetadataForTab:tab];
    if (pendingRemote == tab) {
        pendingRemote = nil;
        [self presentError:[NSString stringWithFormat:@"%@ · %@", tab.title, message]];
    }
    [self syncTabs];
}

- (void)connectedTab:(RemoteTab *)tab {
    tab->connecting = NO;
    tab->failure = nil;
    try {
        /* retain the identity for labels even while the connection is down. */
        tab->origin = tab->session->OpenLibrary();
    } catch (const api::Error &error) {
        [self connectionFailed:tab message:Text(error.what())];
        return;
    }
    if (pendingRemote == tab || activeRemote == tab) {
        [self activateTab:tab];
    } else {
        [self syncTabs];
    }
    [self reloadQueueMetadataForTab:tab];
}

- (void)openConnection:(NSDictionary *)connection selection:(TabSelection)selection {
    if (!core || closing) {
        return;
    }
    RemoteTab *tab = [self tabForConnection:connection];
    /* the checked connection owns the tab even when creating or connecting its session fails. */
    if (!tab) {
        tab = [RemoteTab new];
        tab->connection = connection;
        [remoteTabs addObject:tab];
    }
    [self openTab:tab selection:selection];
}

- (void)openTab:(RemoteTab *)tab selection:(TabSelection)selection {
    NSDictionary *connection = tab->connection;
    if (!tab->connecting && [tab connected]) {
        pendingRemote = nil;
        if (tab == activeRemote && library) {
            [self syncTabs];
            return;
        }
        [self activateTab:tab];
        return;
    }
    /* a click selects the tab even if the retry fails. opening a new server from
    the editor leaves the current library available until it connects. */
    if (selection == TabSelection::Immediate && activeRemote != tab && ![self selectUnavailableTab:tab]) {
        [self syncTabs];
        return;
    }
    if (selection != TabSelection::Background) {
        pendingRemote = tab;
        status.stringValue = [NSString stringWithFormat:@"Connecting to %@…", connectionName(connection)];
    }
    if (tab->connecting) {
        [self syncTabs];
        return;
    }
    if (tab == daemonTab && tab->failure) {
        api::Settings settings(MC_SETTINGS_APPLICATION);
        if (localDaemon::Start(*core, settings, appkit::RuntimeDirectory()) != MC_OK) {
            [self connectionFailed:tab message:@"Could not start musikcubed."];
            return;
        }
    }
    tab->failure = nil;
    tab->disconnectedByUser = NO;
    try {
        if (!tab->session) {
            if (!validPort(connection[appkit::remoteKey::websocketPort]) || !validPort(connection[appkit::remoteKey::httpPort])) {
                [self connectionFailed:tab message:@"Enter valid ports (1–65535)."];
                return;
            }
            const auto server = appkit::RemoteLibraryFromFields(connection);
            auto session = std::make_unique<api::RemoteSession>(server.Options());
            __weak Browser *weakSelf = self;
            __weak RemoteTab *weakTab = tab;
            tab->listener =
                session->RegisterListener(*core, [weakSelf, weakTab](const mc_remote_session_event &event) {
                    Browser *app = weakSelf;
                    RemoteTab *remote = weakTab;
                    if (!app || app->closing || !remote || !remote->session || remote->connecting ||
                        remote->disconnectedByUser || event.type != MC_REMOTE_SESSION_STATE_CHANGED ||
                        event.payload.state != remote->session->State()) {
                        return;
                    }
                    /* Keep the error visible during automatic retries. Only the
                       selected tab should reload its library when it recovers. */
                    if (event.payload.state == MC_REMOTE_CONNECTED && remote->failure) {
                        [app connectedTab:remote];
                    } else if (event.payload.state == MC_REMOTE_AUTHENTICATION_FAILED) {
                        [app connectionFailed:remote message:@"The server rejected the password."];
                    } else if (event.payload.state == MC_REMOTE_DISCONNECTED && !remote->failure) {
                        [app connectionFailed:remote message:@"The server disconnected."];
                    }
                });
            tab->session = std::move(session);
        }
        tab->connecting = YES;
        [self syncTabs];
        /* a later click chooses which connection takes focus, regardless of reply order. */
        const auto attempt = ++tab->attempt;
        tab->session->Connect(
            *core, [self, tab, attempt](mc_result result, mc_remote_state, std::string_view detail) {
                if (closing || tab->attempt != attempt ||
                    (tab != daemonTab && ![remoteTabs containsObject:tab]))
                {
                    return;
                }
                /* The socket can drop or recover before the first result reaches the main thread. */
                if (![tab connected]) {
                    NSString *message = detail.empty() ? @"Could not connect to the server." : Text(detail);
                    [self connectionFailed:tab message:result == MC_OK ? @"The server disconnected." : message];
                    return;
                }
                [self connectedTab:tab];
            });
    } catch (const api::Error &error) {
        [self connectionFailed:tab message:Text(error.what())];
    }
}
@end
