#import "Browser.h"
#include "../shared/LocalDaemon.h"

namespace localDaemon = musik::cube::daemon;

static NSString *const profilesKey = @"Connections";
static NSString *const checkedKey = @"OpenConnectionIDs";
static NSString *const selectedKey = @"SelectedConnectionID";

namespace {
void addItem(NSPopUpButton *button, NSString *title, NSInteger tag) {
    [button addItemWithTitle:title];
    button.lastItem.tag = tag;
}

constexpr NSInteger defaultBitrateKbps = 128;
constexpr NSInteger bitratesKbps[] = {64, 96, defaultBitrateKbps, 192, 196, 256, 320};
constexpr NSSize initialEditorSize = {616, 304};
constexpr CGFloat connectionRowHeight = 27;
constexpr CGFloat listWidth = 190, checkWidth = 24, titleWidth = 150;
constexpr CGFloat portWidth = 75, connectionFieldWidth = 270;
constexpr CGFloat topMargin = 16, bottomMargin = 18;
constexpr CGFloat sectionSpacing = 14, formSpacing = 18, buttonSpacing = 10;
NSString *const invalidEndpoint = @"Enter a host and ports from 1 to 65535.";
NSString *const duplicateName = @"Connection names must be unique.";
NSString *const saveFailed = @"Could not save connections. Try again.";
NSString *const staleSettings = @"Connections changed. Restart before editing.";
NSString *const passwordNotice = @"Passwords are saved as plain text.";
constexpr CGFloat headingSize = 15, applyWidth = 80;
constexpr CGFloat failureTitleSize = 16, failureDetailSize = 13, failureLineGap = 5;
} // namespace

enum class TabSelection { Background, WhenConnected, Immediate };

@interface RemoteTab : NSObject {
  @public
    NSDictionary *profile;
    LibraryView view;
    std::unique_ptr<api::RemoteSession> session;
    api::Listener listener;
    std::optional<api::Library> origin;
    BOOL connecting;
    BOOL disconnectedByUser;
    uint64_t attempt;
    NSString *failure;
}
- (BOOL)connected;
- (void)close;
@end
@implementation RemoteTab
- (BOOL)connected {
    return session && session->State() == MC_REMOTE_CONNECTED;
}
- (void)close {
    listener.UnregisterListener();
    origin.reset();
    session.reset();
}
@end

static NSArray<NSDictionary *> *connections() { return appkit::Preferences()[profilesKey] ?: @[]; }

static NSArray<NSString *> *checkedConnections() { return appkit::Preferences()[checkedKey] ?: @[]; }

static NSString *trim(NSString *text) {
    return [text stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}

static BOOL validPort(NSString *value) {
    return [value rangeOfCharacterFromSet:NSCharacterSet.decimalDigitCharacterSet.invertedSet].location ==
               NSNotFound &&
           value.integerValue >= 1 && value.integerValue <= UINT16_MAX;
}

static NSString *connectionName(NSDictionary *profile) {
    NSString *name = trim(profile[@"name"]);
    return name.length ? name : trim(profile[@"host"]);
}

static BOOL sameEndpoint(NSDictionary *a, NSDictionary *b) {
    return a && b && [trim(a[@"host"]) caseInsensitiveCompare:trim(b[@"host"])] == NSOrderedSame &&
           [a[@"ws"] isEqual:b[@"ws"]] && [a[@"http"] isEqual:b[@"http"]] && [a[@"tls"] isEqual:b[@"tls"]];
}

static BOOL sameTranscoder(NSDictionary *a, NSDictionary *b) {
    NSInteger mode = [a[@"transcode"] integerValue];
    return mode == [b[@"transcode"] integerValue] &&
           (mode == MC_REMOTE_TRANSCODE_ORIGINAL ||
            ([a[@"format"] integerValue] == [b[@"format"] integerValue] &&
             [a[@"bitrate"] integerValue] == [b[@"bitrate"] integerValue]));
}

static NSDictionary *profileWithID(NSArray<NSDictionary *> *profiles, NSString *key) {
    for (NSDictionary *profile in profiles) {
        if ([profile[@"id"] isEqual:key]) {
            return profile;
        }
    }
    return nil;
}

/* editing a row and checking it are independent. only Apply changes the live sessions. */
@interface ConnectionEditor : NSPanel <NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate> {
    NSMutableArray<NSDictionary *> *profiles;
    NSMutableSet<NSString *> *checked;
    NSTableView *list;
    NSTextField *name, *host, *password, *ws, *http, *message;
    NSButton *tls, *server, *remove, *apply;
    NSPopUpButton *transcode, *bitrate, *format;
}
- (instancetype)initWithSelection:(NSString *)key error:(NSString *)error;
@property(nonatomic, readonly) NSArray<NSDictionary *> *profiles;
@property(nonatomic, readonly) NSSet<NSString *> *checked;
@end

@implementation ConnectionEditor
- (NSArray<NSDictionary *> *)profiles {
    return profiles;
}
- (NSSet<NSString *> *)checked {
    return checked;
}

- (NSTextField *)field:(NSString *)key label:(NSString *)label {
    NSTextField *field =
        [key isEqual:@"password"] ? [NSSecureTextField new] : [NSTextField textFieldWithString:@""];
    field.identifier = key;
    field.delegate = self;
    [field setAccessibilityLabel:label];
    return field;
}
- (instancetype)initWithSelection:(NSString *)key error:(NSString *)error {
    self = [super initWithContentRect:NSRect{NSZeroPoint, initialEditorSize}
                            styleMask:NSWindowStyleMaskTitled
                              backing:NSBackingStoreBuffered
                                defer:NO];
    if (!self) {
        return nil;
    }
    self.title = @"Connections";
    self.releasedWhenClosed = NO;
    profiles = [connections() mutableCopy];
    checked = [NSMutableSet setWithArray:checkedConnections()];

    list = [NSTableView new];
    list.identifier = @"connections";
    list.headerView = nil;
    list.rowHeight = connectionRowHeight;
    list.allowsEmptySelection = NO;
    list.style = NSTableViewStyleFullWidth;
    NSTableColumn *toggle = [[NSTableColumn alloc] initWithIdentifier:@"open"];
    toggle.minWidth = checkWidth - 2;
    toggle.width = checkWidth;
    toggle.resizingMask = NSTableColumnNoResizing;
    [list addTableColumn:toggle];
    NSTableColumn *title = [[NSTableColumn alloc] initWithIdentifier:@"title"];
    title.width = titleWidth;
    [list addTableColumn:title];
    list.dataSource = self;
    list.delegate = self;
    NSScrollView *scroll = [NSScrollView new];
    scroll.borderType = NSBezelBorder;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.documentView = list;

    NSButton *add = [NSButton buttonWithTitle:@"New" target:self action:@selector(addProfile:)];
    remove = [NSButton buttonWithTitle:@"Remove…" target:self action:@selector(removeProfile:)];
    add.identifier = @"new";
    remove.identifier = @"remove";
    NSStackView *actions = [NSStackView stackViewWithViews:@[ add, remove ]];

    /* keep both profile actions inside the list column when their titles grow. */
    [scroll.widthAnchor constraintEqualToConstant:std::max(listWidth, actions.fittingSize.width)].active = YES;

    name = [self field:@"name" label:@"Connection name"];
    name.placeholderString = @"Defaults to host";
    host = [self field:@"host" label:@"Host"];
    password = [self field:@"password" label:@"Password"];
    password.placeholderString = @"Optional";
    ws = [self field:@"ws" label:@"WebSocket port"];
    http = [self field:@"http" label:@"Audio port"];
    tls = [NSButton checkboxWithTitle:@"Use TLS" target:self action:@selector(fieldsChanged:)];
    server = [NSButton checkboxWithTitle:@"Control playback on server"
                                  target:self
                                  action:@selector(fieldsChanged:)];
    tls.identifier = @"tls";
    server.identifier = @"playback";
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
    transcode = popup(@"transcode", @"Streaming mode");
    addItem(transcode, @"Original", MC_REMOTE_TRANSCODE_ORIGINAL);
    addItem(transcode, @"Transcode unrecognized formats", MC_REMOTE_TRANSCODE_UNRECOGNIZED);
    addItem(transcode, @"Always transcode", MC_REMOTE_TRANSCODE_ALWAYS);

    format = popup(@"format", @"Transcoding format");
    addItem(format, @"MP3", MC_REMOTE_TRANSCODER_MP3);
    addItem(format, @"Opus", MC_REMOTE_TRANSCODER_OPUS);
    addItem(format, @"Ogg Vorbis", MC_REMOTE_TRANSCODER_OGG);
    addItem(format, @"FLAC (lossless)", MC_REMOTE_TRANSCODER_FLAC);
    addItem(format, @"AAC", MC_REMOTE_TRANSCODER_AAC);
    bitrate = popup(@"bitrate", @"Transcoding bitrate");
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

    NSTextField *heading = [NSTextField labelWithString:@"Connections"];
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
    if (!profiles.count) {
        [self addProfile:nil];
    } else {
        NSInteger row = [profiles indexOfObject:profileWithID(profiles, key)];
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
    return profiles.count;
}
- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)row {
    NSDictionary *profile = profiles[row];
    NSString *title = connectionName(profile);
    if ([column.identifier isEqual:@"open"]) {
        NSButton *box = [NSButton checkboxWithTitle:@"" target:self action:@selector(toggleConnection:)];
        box.state = [checked containsObject:profile[@"id"]];
        box.tag = row;
        [box setAccessibilityLabel:[@"Connect to " stringByAppendingString:title]];
        return box;
    }
    NSTableCellView *cell = [NSTableCellView new];
    NSTextField *label = [NSTextField labelWithString:title];
    label.lineBreakMode = NSLineBreakByTruncatingTail;
    label.translatesAutoresizingMaskIntoConstraints = NO;
    [cell addSubview:label];
    cell.textField = label;
    [NSLayoutConstraint activateConstraints:@[
        [label.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor],
        [label.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-4],
        [label.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor]
    ]];
    return cell;
}
- (void)toggleConnection:(NSButton *)box {
    NSString *key = profiles[box.tag][@"id"];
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
    NSDictionary *profile = row >= 0 && row < (NSInteger)profiles.count ? profiles[row] : nil;
    for (NSTextField *field in @[ name, host, password, ws, http ]) {
        field.enabled = profile != nil;
        field.stringValue = profile[field.identifier] ?: @"";
    }
    tls.state = [profile[@"tls"] boolValue];
    server.state = [profile[@"playback"] boolValue];
    tls.enabled = server.enabled = remove.enabled = profile != nil;
    NSInteger rate = [profile[@"bitrate"] integerValue];
    if (rate > 0 && [bitrate indexOfItemWithTag:rate] == -1) {
        addItem(bitrate, [NSString stringWithFormat:@"%ld kbps", (long)rate], rate);
    }
    for (NSPopUpButton *popup in @[ transcode, format, bitrate ]) {
        if (![popup selectItemWithTag:[profile[popup.identifier] integerValue]]) {
            [popup selectItemWithTag:popup == bitrate ? defaultBitrateKbps : 0];
        }
    }
    [self validateProfiles];
}
- (void)controlTextDidChange:(NSNotification *)note {
    [self fieldsChanged:note.object];
}
- (void)fieldsChanged:(id)sender {
    NSInteger row = list.selectedRow;
    if (row < 0) {
        return;
    }
    NSDictionary *old = profiles[row];
    NSMutableDictionary *draft = [old mutableCopy];
    for (NSTextField *field in @[ name, host, password, ws, http ]) {
        draft[field.identifier] = field.stringValue;
    }
    draft[@"tls"] = @(tls.state == NSControlStateValueOn);
    draft[@"playback"] = @(server.state == NSControlStateValueOn);
    draft[@"transcode"] = @(transcode.selectedTag);
    draft[@"bitrate"] = @(bitrate.selectedTag);
    draft[@"format"] = @(format.selectedTag);
    /* a saved password belongs to the original endpoint only. */
    if (!sameEndpoint(old, draft)) {
        draft[@"allow_untrusted"] = @NO;
        NSDictionary *stored = profileWithID(connections(), draft[@"id"]);
        if (stored) {
            password.stringValue = sameEndpoint(stored, draft) ? stored[@"password"] : @"";
            draft[@"password"] = password.stringValue;
        }
    }
    profiles[row] = draft;
    if (sender == name || sender == host) {
        NSTableCellView *cell = [list viewAtColumn:1 row:row makeIfNecessary:NO];
        cell.textField.stringValue = connectionName(draft);
        NSButton *box = [list viewAtColumn:0 row:row makeIfNecessary:NO];
        [box setAccessibilityLabel:[@"Connect to " stringByAppendingString:cell.textField.stringValue ?: @""]];
    }
    [self validateProfiles];
}
- (void)validateProfiles {
    transcode.enabled = server.enabled && server.state == NSControlStateValueOff;
    format.enabled = transcode.enabled && transcode.selectedTag != MC_REMOTE_TRANSCODE_ORIGINAL;
    bitrate.hidden = format.selectedTag == MC_REMOTE_TRANSCODER_FLAC;
    bitrate.enabled = format.enabled && !bitrate.hidden;
    NSString *error = nil;
    NSMutableSet *names = [NSMutableSet setWithObject:@"local"];
    for (NSDictionary *profile in profiles) {
        NSString *title = connectionName(profile).lowercaseString;
        if (!trim(profile[@"host"]).length || !validPort(profile[@"ws"]) || !validPort(profile[@"http"])) {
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
- (void)addProfile:(id)sender {
    NSString *key = appkit::NewConnectionID();
    [profiles addObject:@{
        @"id" : key,
        @"name" : @"",
        @"host" : @"localhost",
        @"password" : @"",
        @"ws" : @(MC_REMOTE_DEFAULT_WEBSOCKET_PORT).stringValue,
        @"http" : @(MC_REMOTE_DEFAULT_HTTP_PORT).stringValue,
        @"tls" : @NO,
        @"playback" : @NO
    }];
    [checked addObject:key];
    [list reloadData];
    [self selectRow:profiles.count - 1];
    [self makeFirstResponder:name];
}
- (void)removeProfile:(id)sender {
    NSInteger row = list.selectedRow;
    if (row < 0) {
        return;
    }
    NSAlert *alert = [NSAlert new];
    alert.messageText = [NSString stringWithFormat:@"Remove “%@”?", connectionName(profiles[row])];
    alert.informativeText = @"Apply to remove this connection and its password from this Mac.";
    Confirm(self, alert, @"Remove", ^{
        [checked removeObject:profiles[row][@"id"]];
        [profiles removeObjectAtIndex:row];
        [list reloadData];
        if (profiles.count) {
            [self selectRow:MIN(row, (NSInteger)profiles.count - 1)];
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
    [self validateProfiles];
    if (!apply.enabled) {
        return;
    }
    for (NSUInteger i = 0; i < profiles.count; ++i) {
        NSMutableDictionary *saved = [profiles[i] mutableCopy];
        saved[@"name"] = trim(saved[@"name"]);
        saved[@"host"] = trim(saved[@"host"]);
        profiles[i] = saved;
    }
    const auto result = appkit::SaveConnections(profiles, checked.allObjects);
    if (result != MC_OK) {
        message.textColor = NSColor.systemRedColor;
        message.stringValue = result == MC_ERROR_STALE_SNAPSHOT ? staleSettings : saveFailed;
        message.toolTip = message.stringValue;
        return;
    }
    [self.sheetParent endSheet:self returnCode:NSModalResponseOK];
}
@end

@implementation Browser (Connections)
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
    NSMutableDictionary *fields = [@{
        @"name" : @"Local (daemon)", @"host" : @"127.0.0.1", @"ws" : @"7905",
        @"http" : @"7906", @"playback" : @YES
    } mutableCopy];
    if (auto values = api::ReadPluginSettings(*core, localDaemon::PluginGuid)) {
        for (const auto &field : *values) {
            if (field.key == "use_ipv6" && std::get<bool>(field.value)) {
                fields[@"host"] = @"localhost";
            } else if (field.key == "password") {
                fields[@"password"] = Text(std::get<std::string>(field.value));
            } else if (field.key == "websocket_server_port" || field.key == "http_server_port") {
                fields[field.key == "websocket_server_port" ? @"ws" : @"http"] =
                    @(std::get<int32_t>(field.value)).stringValue;
            }
        }
    }
    daemonTab->profile = fields;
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
    [self localLibrary:sender];
    [previous close];
    [self report:settings.Save()];
    [self report:api::ApplyPluginSettings(*core, localDaemon::PluginGuid)];
}
- (void)restoreConnections {
    remoteTabs = [NSMutableArray array];
    hiddenRemotes = [NSMutableArray array];
    NSDictionary *prefs = appkit::Preferences();
    NSString *selected = prefs[selectedKey];
    if (localDaemon::Enabled(api::Settings(MC_SETTINGS_APPLICATION))) {
        [self startLocalDaemon];
    }
    NSArray *checked = checkedConnections();
    for (NSDictionary *profile in connections()) {
        if ([checked containsObject:profile[@"id"]]) {
            [self openConnection:profile
                       selection:[profile[@"id"] isEqual:selected] ? TabSelection::Immediate
                                                                   : TabSelection::Background];
        }
    }
}
- (void)shutdownConnections {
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
        return connectionName(daemonTab->profile);
    }
    for (NSArray *tabs in @[ remoteTabs, hiddenRemotes ]) {
        for (RemoteTab *tab in tabs) {
            if (tab->origin && tab->origin->SameLibrary(origin)) {
                return connectionName(tab->profile);
            }
        }
    }
    return nil;
}
- (RemoteTab *)tabForProfile:(NSDictionary *)profile {
    for (RemoteTab *tab in remoteTabs) {
        if ([tab->profile[@"id"] isEqual:profile[@"id"]]) {
            return tab;
        }
    }
    return nil;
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
    RemoteTab *controller = activeRemote && [activeRemote->profile[@"playback"] boolValue] ? activeRemote : nil;
    return playbackRemote == controller;
}
- (void)syncTabs {
    std::vector<LibraryTab> items{{@"local", @"Local"}};
    if (daemonTab) {
        items.front().title = connectionName(daemonTab->profile);
        items.front().controlsServer = true;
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
        NSString *name = connectionName(tab->profile);
        NSString *title = tab->connecting ? [name stringByAppendingString:@"…"] : name;
        items.push_back({tab->profile[@"id"], title, reason, [tab->profile[@"playback"] boolValue] != NO});
    }
    [libraryBar displayTabs:items selected:selected];
    [self updateTransport];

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
        [self showConnectionMessage:title detail:activeRemote->failure];
    } else if (activeRemote && activeRemote->connecting) {
        NSString *title = [NSString stringWithFormat:@"Connecting to %@…", connectionName(activeRemote->profile)];
        [self showConnectionMessage:title detail:nil];
    } else {
        [self showConnectionMessage:nil detail:nil];
    }
}
- (void)showConnections:(id)sender {
    RemoteTab *selection = activeRemote == daemonTab ? nil : activeRemote;
    if (!selection) {
        for (RemoteTab *tab in remoteTabs) {
            if (tab->failure) {
                selection = tab;
                break;
            }
        }
    }
    [self showConnectionsForTab:selection];
}
- (void)showConnectionsForTab:(RemoteTab *)selection {
    if (!core || closing || window.attachedSheet || (selection && ![remoteTabs containsObject:selection])) {
        return;
    }
    ConnectionEditor *editor =
        [[ConnectionEditor alloc] initWithSelection:selection ? selection->profile[@"id"] : nil
                                              error:selection ? selection->failure : nil];
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(editor);
#endif
    [window beginSheet:editor
        completionHandler:^(NSModalResponse result) {
            if (result == NSModalResponseOK && !closing) {
                [self applyConnections:editor.profiles checked:editor.checked];
            }
        }];
}
- (void)updatePlaybackForTab:(RemoteTab *)tab profile:(NSDictionary *)updated {
    BOOL changed = [tab->profile[@"playback"] boolValue] != [updated[@"playback"] boolValue];
    tab->profile = updated;
    if (changed && tab == activeRemote && [tab connected]) {
        [self activateTab:tab];
    }
}
- (void)applyConnections:(NSArray<NSDictionary *> *)profiles checked:(NSSet<NSString *> *)checked {
    /* Closed tabs keep a disconnected session so rechecking the same server
       can restore its queued tracks. */
    NSMutableSet *reopened = [NSMutableSet set];
    for (RemoteTab *tab in [hiddenRemotes copy]) {
        NSString *key = tab->profile[@"id"];
        NSDictionary *updated = profileWithID(profiles, key);
        if (!updated || !sameEndpoint(tab->profile, updated) ||
            ![tab->profile[@"password"] isEqual:updated[@"password"]] ||
            !sameTranscoder(tab->profile, updated)) {
            if (tab == playbackRemote && ![self useLocalPlayback]) {
                return;
            }
            [hiddenRemotes removeObjectIdenticalTo:tab];
            [tab close];
        } else if (![checked containsObject:key]) {
            tab->profile = updated;
        } else {
            [hiddenRemotes removeObjectIdenticalTo:tab];
            [remoteTabs addObject:tab];
            [reopened addObject:key];
        }
    }
    /* changed credentials or endpoints need a fresh connection. */
    for (RemoteTab *tab in [remoteTabs copy]) {
        NSString *key = tab->profile[@"id"];
        NSDictionary *updated = profileWithID(profiles, key);
        if (!updated || !sameEndpoint(tab->profile, updated) ||
            ![tab->profile[@"password"] isEqual:updated[@"password"]]) {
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
        NSDictionary *updated = profileWithID(profiles, tab->profile[@"id"]);
        if (!sameTranscoder(tab->profile, updated)) {
            /* the session copies its encoding options. replace it in place so a background
            edit can't take focus or redirect playback. old callbacks check tab identity. */
            if (tab == playbackRemote && ![self useLocalPlayback]) {
                return;
            }
            RemoteTab *replacement = [RemoteTab new];
            replacement->profile = updated;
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
        [self updatePlaybackForTab:tab profile:updated];
    }
    [self syncTabs];
    for (NSDictionary *profile in profiles) {
        if ([checked containsObject:profile[@"id"]]) {
            RemoteTab *tab = [self tabForProfile:profile];
            if (!tab || [reopened containsObject:profile[@"id"]] ||
                (!tab->disconnectedByUser && !tab->connecting && ![tab connected])) {
                [self openConnection:profile selection:TabSelection::WhenConnected];
            }
        }
    }
}
- (LibraryView &)libraryView {
    return activeRemote ? activeRemote->view : localView;
}
- (const api::Library &)playlistLibrary {
    /* the tab's identity handle shares the session but never receives the browsing filter. */
    return activeRemote ? *activeRemote->origin : *library;
}
- (void)selectTab:(RemoteTab *)tab {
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
    if (tab && tab != daemonTab) {
        appkit::SetPreference(selectedKey, tab->profile[@"id"]);
    } else {
        appkit::SetPreference(selectedKey, nil);
    }
}
- (void)localLibrary:(id)sender {
    if (!core || closing) {
        return;
    }
    if (daemonTab) {
        [self openTab:daemonTab selection:TabSelection::Immediate];
        return;
    }
    pendingRemote = nil;
    if (![self useLocalPlayback]) {
        [self syncTabs];
        return;
    }
    auto result = core->SelectLibrary(MC_LIBRARY_LOCAL);
    if (result != MC_OK) {
        [self syncTabs];
        [self report:result];
        return;
    }
    [self selectTab:nil];
    [self syncTabs];
    [self displayLibrary:core->GetLibrary()];
}
- (BOOL)selectUnavailableTab:(RemoteTab *)tab {
    if (![self useLocalPlayback]) {
        return NO;
    }
    [self selectTab:tab];
    [self displayLibrary:std::nullopt];
    return YES;
}
- (void)chooseLibrary:(NSSegmentedControl *)sender {
    if (sender.selectedSegment < 0) {
        return;
    }
    NSInteger index = [sender tagForSegment:sender.selectedSegment];
    if (index == 0) {
        [self localLibrary:sender];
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
}
- (void)reconnect:(id)sender {
    if (activeRemote && !activeRemote->connecting && ![activeRemote connected]) {
        [self openTab:activeRemote selection:TabSelection::Immediate];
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
        if ([tab->profile[@"playback"] boolValue]) {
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
        [self selectTab:tab];
        [self syncTabs];
        [self displayLibrary:core->GetLibrary()];
    } catch (const api::Error &error) {
        [self syncTabs];
        [self report:error.Result()];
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
    [self reloadQueueMetadata];
    return YES;
}
- (NSMenu *)menuForLibraryTab:(NSInteger)tag {
    if (tag < 1 || tag > (NSInteger)remoteTabs.count) {
        return nil;
    }
    RemoteTab *tab = remoteTabs[tag - 1];
    BOOL online = tab->connecting || [tab connected];
    NSMenu *menu = [NSMenu new];
    [menu addItemWithTitle:online ? @"Disconnect" : @"Reconnect"
                    action:online ? @selector(disconnectLibrary:) : @selector(reconnectLibrary:)
             keyEquivalent:@""];
    NSString *mode =
        [tab->profile[@"playback"] boolValue] ? @"Stream to this computer" : @"Control playback on the server";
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
    NSMutableArray *profiles = [connections() mutableCopy];
    NSDictionary *saved = profileWithID(profiles, tab->profile[@"id"]);
    if (!saved) {
        return;
    }
    NSMutableDictionary *updated = [saved mutableCopy];
    updated[@"playback"] = @(![saved[@"playback"] boolValue]);
    [profiles replaceObjectAtIndex:[profiles indexOfObject:saved] withObject:updated];
    appkit::SetPreference(profilesKey, profiles);
    [self updatePlaybackForTab:tab profile:updated];
    [self syncTabs];
}
- (void)editConnection:(NSMenuItem *)sender {
    [self showConnectionsForTab:sender.representedObject];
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
- (void)hideTab:(RemoteTab *)tab {
    if (![self disconnectTab:tab]) {
        return;
    }
    if (tab == activeRemote) {
        [self localLibrary:nil];
        if (activeRemote) {
            return;
        }
    }
    [remoteTabs removeObjectIdenticalTo:tab];
    [hiddenRemotes addObject:tab];
    [self syncTabs];
}
- (void)removeTab:(RemoteTab *)tab {
    if (tab == activeRemote) {
        [self localLibrary:nil];
        if (activeRemote) {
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
    [self hideTab:tab];
    if ([remoteTabs containsObject:tab]) {
        return;
    }
    NSMutableArray *checked = [checkedConnections() mutableCopy];
    [checked removeObject:tab->profile[@"id"]];
    appkit::SetPreference(checkedKey, checked);
}
- (void)closeConnection:(NSButton *)sender {
    if (sender.tag < 1 || sender.tag > (NSInteger)remoteTabs.count) {
        return;
    }
    RemoteTab *tab = remoteTabs[sender.tag - 1];
    NSAlert *alert = [NSAlert new];
    alert.messageText = [NSString stringWithFormat:@"Close “%@”?", connectionName(tab->profile)];
    alert.informativeText = @"Closing this tab disconnects the server. You can reopen it from Connections.";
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
- (void)connectionFailed:(RemoteTab *)tab message:(NSString *)message {
    tab->connecting = NO;
    tab->failure = message;
    [self reloadQueueMetadata];
    if (pendingRemote == tab) {
        pendingRemote = nil;
        [self presentError:[NSString stringWithFormat:@"%@ · %@", connectionName(tab->profile), message]];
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
    [self reloadQueueMetadata];
}
- (void)openConnection:(NSDictionary *)profile selection:(TabSelection)selection {
    if (!core || closing) {
        return;
    }
    RemoteTab *tab = [self tabForProfile:profile];
    /* the checked profile owns the tab even when creating or connecting its session fails. */
    if (!tab) {
        tab = [RemoteTab new];
        tab->profile = profile;
        [remoteTabs addObject:tab];
    }
    [self openTab:tab selection:selection];
}
- (void)openTab:(RemoteTab *)tab selection:(TabSelection)selection {
    NSDictionary *profile = tab->profile;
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
        status.stringValue = [NSString stringWithFormat:@"Connecting to %@…", connectionName(profile)];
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
            if (!validPort(profile[@"ws"]) || !validPort(profile[@"http"])) {
                [self connectionFailed:tab message:@"Enter valid ports (1–65535)."];
                return;
            }
            const auto server = appkit::ServerProfileFromFields(profile);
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
