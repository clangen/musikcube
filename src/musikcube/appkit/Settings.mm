#import "Browser.h"

namespace {
constexpr CGFloat verticalMargin = 18, minimumWidth = 320;
constexpr CGFloat gridRowGap = 9, gridColumnGap = 10;
constexpr NSSize initialSettingsSize = {400, 200};
constexpr NSSize tintSize = {52, 25};
constexpr CGFloat preampWidth = 160;
NSString *const glassPreference = @"LiquidGlass";
NSString *const peakMeterPreference = @"PeakMeterColors";
} // namespace

BOOL AppKitSupportsGlass() {
#ifdef __MAC_26_0
    if (@available(macOS 26.0, *)) {
        return YES;
    }
#endif
    return NO;
}
BOOL AppKitLiquidGlass() {
    NSNumber *saved = appkit::Preferences()[glassPreference];
    return AppKitSupportsGlass() && (!saved || saved.boolValue);
}
BOOL PeakMeterColorsEnabled() {
    return [appkit::Preferences()[peakMeterPreference] boolValue];
}

void CenterDialog(NSWindow *dialog, NSWindow *parent, NSSize size) {
    NSRect frame = NSMakeRect(floor(NSMidX(parent.frame)) - floor(size.width / 2),
                              floor(NSMidY(parent.frame)) - floor(size.height / 2), size.width, size.height);
    [dialog setFrame:[dialog constrainFrameRect:frame toScreen:parent.screen] display:YES];
}

void FitSettingsPanel(NSView *view, NSWindow *parent) {
    NSSize fit = view.fittingSize;
    NSRect content = NSMakeRect(0, 0, std::max(minimumWidth, fit.width + 2 * appkit::panelMargin),
                                fit.height + 2 * verticalMargin);
    CenterDialog(view.window, parent, [view.window frameRectForContentRect:content].size);
}

static NSPopUpButton *choices(NSArray<NSString *> *names, id owner, SEL action) {
    NSPopUpButton *view = [NSPopUpButton new];
    [view addItemsWithTitles:names];
    view.target = owner;
    view.action = action;
    return view;
}
NSTextField *SettingsLabel(NSString *title) {
    NSTextField *label = [NSTextField labelWithString:title];
    label.alignment = NSTextAlignmentRight;
    return label;
}
NSGridView *SettingsGrid(NSArray *rows) {
    NSGridView *grid = [NSGridView gridViewWithViews:rows];
    grid.rowSpacing = gridRowGap;
    grid.columnSpacing = gridColumnGap;
    grid.yPlacement = NSGridCellPlacementCenter;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [grid columnAtIndex:1].xPlacement = NSGridCellPlacementLeading;
    return grid;
}
static NSArray *row(NSString *name, NSView *control) {
    return @[ SettingsLabel(name), control ];
}
static void redraw(NSView *view) {
    view.needsDisplay = YES;
    for (NSView *child in view.subviews) {
        redraw(child);
    }
}
@implementation Browser (Settings)
- (void)settings:(NSString *)name fields:(NSArray *)fields {
    [self settings:name view:SettingsGrid(fields)];
}
- (void)settings:(NSString *)name view:(NSView *)view {
    if (!settingsPanel) {
        settingsPanel = [[NSPanel alloc] initWithContentRect:NSRect{NSZeroPoint, initialSettingsSize}
                                                   styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
        settingsPanel.releasedWhenClosed = NO;
    }
    settingsPanel.title = [name stringByAppendingString:@" Settings"];
    NSView *content = [NSView new];
    [content addSubview:view];
    view.translatesAutoresizingMaskIntoConstraints = NO;
    [NSLayoutConstraint activateConstraints:@[
        [view.topAnchor constraintEqualToAnchor:content.topAnchor constant:verticalMargin],
        [view.leadingAnchor constraintEqualToAnchor:content.leadingAnchor constant:appkit::panelMargin]
    ]];
    settingsPanel.contentView = content;
    FitSettingsPanel(view, window);
    ShowWindow(settingsPanel);
}
- (void)showAppearance:(id)sender {
    appearanceChoice = choices(AppKitThemes(), self, @selector(themeChanged:));
    [appearanceChoice selectItemAtIndex:AppKitThemeIndex()];

    NSColorWell *well = [NSColorWell new];
    well.identifier = @"colorTint";
    well.color = AppKitTint() ?: ThemeColor(@"accent");
    well.target = self;
    well.action = @selector(tintChanged:);
    NSButton *reset = [NSButton buttonWithTitle:@"Reset" target:self action:@selector(resetTint:)];
    NSStackView *tint = [NSStackView stackViewWithViews:@[ well, reset ]];
    [well.widthAnchor constraintEqualToConstant:tintSize.width].active = YES;
    [well.heightAnchor constraintEqualToConstant:tintSize.height].active = YES;

    visualizerChoice = choices(@[], self, @selector(providerChanged:));
    for (auto &name : api::ListVisualizers(*core)) {
        [visualizerChoice addItemWithTitle:Text(name)];
    }
    NSString *saved = appkit::Preferences()[@"Visualizer"];
    if (saved) {
        [visualizerChoice selectItemWithTitle:saved];
    }
    visualizerChoice.enabled = visualizerChoice.numberOfItems > 0;

    NSMutableArray *fields = [@[ row(@"Theme", appearanceChoice), row(@"Color tint", tint) ] mutableCopy];
    if (AppKitSupportsGlass()) {
        NSButton *glass = [NSButton checkboxWithTitle:@"Liquid Glass"
                                               target:self
                                               action:@selector(toggleLiquidGlass:)];
        glass.identifier = @"liquidGlass";
        glass.state = AppKitLiquidGlass();
        [fields addObject:row(@"Effects", glass)];
    }

    NSButton *close = [NSButton checkboxWithTitle:@"Close to menu bar"
                                          target:self
                                          action:@selector(toggleCloseToMenuBar:)];
    close.identifier = @"closeToMenuBar";
    close.state = menuBarItem != nil;
    [fields addObject:row(@"Window", close)];

    NSButton *flip = [NSButton checkboxWithTitle:@"Flip transport controls"
                                          target:self
                                          action:@selector(toggleTransportControls:)];
    flip.identifier = @"flipTransportControls";
    flip.state = self.transportControlsFlipped;
    [fields addObject:row(@"Playback", flip)];

    NSButton *meter = [NSButton checkboxWithTitle:@"Peak meter colors"
                                           target:self
                                           action:@selector(togglePeakMeterColors:)];
    meter.identifier = @"peakMeterColors";
    meter.state = PeakMeterColorsEnabled();
    [fields addObject:row(@"Status bar", meter)];
    [fields addObject:row(@"Visualizer", visualizerChoice)];
    [self settings:@"Appearance" fields:fields];
}

- (void)toggleCloseToMenuBar:(NSButton *)sender {
    [self setMenuBarEnabled:sender.state == NSControlStateValueOn];
    sender.state = menuBarItem != nil;
    appkit::SetPreference(appkit::closeToMenuBarKey, @(menuBarItem != nil));
}

- (void)togglePeakMeterColors:(id)sender {
    BOOL enabled = !PeakMeterColorsEnabled();
    appkit::SetPreference(peakMeterPreference, @(enabled));
    spectrumView.needsDisplay = YES;
}
- (void)applyLiquidGlass {
    BOOL enabled = AppKitLiquidGlass();
    tabBackdrop.hidden = sidebarBackdrop.hidden = playbackBackdrop.hidden = summaryBackdrop.hidden = !enabled;
    sidebar.enclosingScrollView.drawsBackground = !enabled;
    [self redrawTheme];
    [self layoutSearch];
    [self layoutPlaylistControls];
}
- (void)toggleLiquidGlass:(id)sender {
    BOOL enabled = !AppKitLiquidGlass();
    appkit::SetPreference(glassPreference, @(enabled));
    [self applyLiquidGlass];
}
- (void)themeChanged:(NSPopUpButton *)sender {
    ApplyAppKitTheme(sender.indexOfSelectedItem);
    [self redrawTheme];
}
- (void)applyTint:(NSColor *)color {
    SetAppKitTint(color);
    [self redrawTheme];
}
- (void)redrawTheme {
    window.backgroundColor = ThemeColor(@"background");
    sidebar.enclosingScrollView.backgroundColor = sidebar.backgroundColor =
        AppKitLiquidGlass() ? NSColor.clearColor : ThemeColor(@"background");
    for (NSTableView *table in [panes arrayByAddingObject:tracks]) {
        table.enclosingScrollView.backgroundColor = table.backgroundColor = ThemeColor(@"surface");
    }
    for (NSWindow *w in NSApp.windows) {
        redraw(w.contentView);
    }
}
- (void)tintChanged:(NSColorWell *)well {
    [self applyTint:well.color];
}
- (void)resetTint:(id)sender {
    [self applyTint:nil];
    [self showAppearance:nil];
}
- (void)providerChanged:(NSPopUpButton *)sender {
    appkit::SetPreference(@"Visualizer", sender.titleOfSelectedItem);
}
- (void)configureOutput:(id)sender {
    auto output = api::ReadOutputConfiguration(*core);
    NSPopUpButton *driver = choices(@[], self, @selector(driverChanged:));
    for (auto &name : output.drivers) {
        [driver addItemWithTitle:Text(name)];
    }
    [driver selectItemWithTitle:Text(output.selectedDriver)];
    NSPopUpButton *device = choices(@[], self, @selector(deviceChanged:));
    NSMenuItem *selected = [device.menu addItemWithTitle:@"System Default" action:nil keyEquivalent:@""];
    selected.representedObject = @[ Text(output.selectedDriver), @"" ];
    for (auto &d : output.devices) {
        if (d.id.empty()) {
            continue;
        }
        NSMenuItem *entry = [device.menu addItemWithTitle:Text(d.name) action:nil keyEquivalent:@""];
        entry.representedObject = @[ Text(output.selectedDriver), Text(d.id) ];
        if (d.id == output.selectedDevice.id) {
            selected = entry;
        }
    }
    [device selectItem:selected];
    NSPopUpButton *mode = choices(@[ @"Gapless", @"Crossfade" ], self, @selector(modeChanged:));
    [mode selectItemAtIndex:output.transport];
    NSMutableArray *fields =
        [@[ row(@"Driver", driver), row(@"Device", device), row(@"Playback", mode) ] mutableCopy];
    mc_playback_gain_settings gain{};
    if (mc_playback_get_gain_settings(&gain) == MC_OK) {
        NSPopUpButton *replay = choices(@[ @"Off", @"Track", @"Album" ], self, @selector(replayChanged:));
        [replay selectItemAtIndex:gain.replay_gain];
        NSSlider *pre = [NSSlider sliderWithValue:gain.preamp_db
                                         minValue:-appkit::maxGainDb
                                         maxValue:appkit::maxGainDb
                                           target:self
                                           action:@selector(preampChanged:)];
        [pre.widthAnchor constraintEqualToConstant:preampWidth].active = YES;
        [fields addObject:row(@"ReplayGain", replay)];
        [fields addObject:row(@"Preamp (dB)", pre)];
    }
    [self settings:@"Audio" fields:fields];
}
- (void)reloadOutput:(mc_result)result {
    [self report:result == MC_OK ? api::ReloadOutput(*core) : result];
    [self configureOutput:nil];
}
- (void)driverChanged:(NSPopUpButton *)v {
    [self reloadOutput:api::SelectOutputDriver(*core, v.titleOfSelectedItem.UTF8String)];
}
- (void)deviceChanged:(NSPopUpButton *)v {
    NSArray *info = v.selectedItem.representedObject;
    [self reloadOutput:api::SelectOutputDevice(*core, [info[0] UTF8String], [info[1] UTF8String])];
}
- (void)modeChanged:(NSPopUpButton *)v {
    [self reloadOutput:api::SetOutputTransport((mc_output_transport)v.indexOfSelectedItem)];
}
- (void)replayChanged:(NSPopUpButton *)v {
    [self report:api::SetReplayGain(static_cast<mc_replay_gain_mode>(v.indexOfSelectedItem))];
}
- (void)preampChanged:(NSSlider *)v {
    [self report:mc_playback_set_preamp(v.doubleValue)];
}
- (void)librarySettings:(id)sender {
    NSButton *add = [NSButton buttonWithTitle:@"Add folders…" target:self action:@selector(addFolders:)];
    NSPopUpButton *paths = choices(@[], nil, nil);
    if (indexer) {
        for (auto &path : indexer->Paths()) {
            [paths addItemWithTitle:Text(path)];
        }
    }
    NSButton *remove = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeSelectedFolder:)];
    remove.identifier = paths.titleOfSelectedItem;
    paths.target = self;
    paths.action = @selector(folderSelected:);
    NSStackView *folderControls = [NSStackView stackViewWithViews:@[ paths, remove ]];
    NSButton *scan = [NSButton buttonWithTitle:@"Rescan" target:self action:@selector(rescan:)];
    NSButton *stop = [NSButton buttonWithTitle:@"Stop" target:self action:@selector(cancelScan:)];
    const BOOL local = ![self browsingRemote];
    for (NSButton *button in @[ add, scan, stop ]) {
        button.enabled = local;
    }
    remove.enabled = local && paths.numberOfItems;
    [self settings:@"Library"
            fields:@[
                row(@"Music folders", folderControls), row(@"", add),
                row(@"Indexing", [NSStackView stackViewWithViews:@[ scan, stop ]])
            ]];
}
- (void)folderSelected:(NSPopUpButton *)paths {
    NSStackView *group = (NSStackView *)paths.superview;
    group.arrangedSubviews.lastObject.identifier = paths.titleOfSelectedItem;
}
- (void)removeSelectedFolder:(NSButton *)button {
    if (indexer && button.identifier && ![self browsingRemote]) {
        [self report:indexer->RemovePath(button.identifier.UTF8String)];
        [self rescan:nil];
        [self librarySettings:nil];
    }
}
@end
