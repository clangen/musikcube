#import "MenuBarPlayer.h"
#import <QuartzCore/QuartzCore.h>
#include <algorithm>
#include <charconv>

namespace {
constexpr CGFloat thumbWidth = 10, thumbHeight = 14;
NSString *const flipPreference = @"FlipTransportControls";
constexpr CGFloat transportGap = 5;
constexpr CGFloat transportInset = 12;
constexpr CGFloat transportVerticalInset = 6;
constexpr CGFloat transportHeight = 64;
constexpr CGFloat transportButtonHeight = 24, transportButtonsWidth = 160;
constexpr CGFloat titleFontSize = 13;
constexpr CGFloat volumeWidth = 100, minimumReadoutWidth = 34;
constexpr size_t maximumArtworkBytes = 32 * 1024 * 1024;
constexpr NSTimeInterval playbackTick = 0.2;
constexpr NSTimeInterval visualizerCheckInterval = 0.2;
enum DockCommand : NSInteger { SourcesLeft, SourcesRight, PlaybackTop, PlaybackBottom, TabsTop, TabsBottom };
} // namespace

static NSMenuItem *item(NSMenu *menu, NSString *title, id target, SEL action, NSString *key = @"",
                        NSInteger tag = 0) {
    NSMenuItem *entry = [menu addItemWithTitle:title action:action keyEquivalent:key];
    entry.target = target;
    entry.tag = tag;
    return entry;
}
static NSMenu *submenu(NSMenu *parent, NSString *title) {
    NSMenuItem *entry = item(parent, title, nil, nil);
    entry.submenu = [[NSMenu alloc] initWithTitle:title];
    return entry.submenu;
}

@interface TransportSliderCell : NSSliderCell
@end
@implementation TransportSliderCell
- (NSRect)barRectFlipped:(BOOL)flipped {
    /* AppKit can invalidate just the native four-point strip. our track and
    thumb fill more of the control, so repaint their full height together. */
    return self.controlView.bounds;
}
- (void)drawBarInside:(NSRect)rect flipped:(BOOL)flipped {
    CGFloat center = NSMidX([self knobRectFlipped:flipped]);
    appkit::ControlStyle::current().drawTrack(self.controlView.bounds, center, self.enabled);
}
- (void)drawKnob:(NSRect)knob {
    NSRect thumb = NSMakeRect(NSMidX(knob) - thumbWidth / 2, NSMidY(self.controlView.bounds) - thumbHeight / 2,
                              thumbWidth, thumbHeight);
    NSAppearance *appearance = self.controlView.effectiveAppearance;
    NSString *match =
        [appearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    BOOL dark = [match isEqual:NSAppearanceNameDarkAqua];
    appkit::ControlStyle::current().drawThumb(thumb, dark, self.highlighted);
}
@end

@interface TransportSlider : NSSlider
@end
@implementation TransportSlider
+ (Class)cellClass {
    return TransportSliderCell.class;
}
@end

/* AppKit advances the cell before sending the action, even for momentary buttons.
only playback and visualizer updates should change the selected state. */
@interface TransportButtonCell : NSButtonCell
@end
@implementation TransportButtonCell
- (NSInteger)nextState {
    return self.state;
}
@end

@interface TransportButton : NSButton {
    NSTrackingArea *hoverArea;
    BOOL hovering;
}
@end
@implementation TransportButton
+ (Class)cellClass {
    return TransportButtonCell.class;
}
/* the custom border fills the frame. AppKit's bezel insets would extend it into the row gap. */
- (NSEdgeInsets)alignmentRectInsets {
    return NSEdgeInsetsZero;
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (hoverArea) {
        [self removeTrackingArea:hoverArea];
    }
    hoverArea = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
             options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:hoverArea];
    hovering = NSPointInRect([self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil],
                             self.bounds);
    self.needsDisplay = YES;
}
- (void)mouseEntered:(NSEvent *)event {
    hovering = YES;
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent *)event {
    hovering = NO;
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
    appkit::ControlStyle::current().drawButton(self, hovering);
}
@end
static NSButton *button(Browser *owner, NSString *symbol, NSString *name, SEL action, NSInteger tag = 0) {
    NSButton *b = [TransportButton buttonWithImage:ThemeIcon(symbol) target:owner action:action];
    b.title = @"";
    [b setAccessibilityLabel:name];
    b.toolTip = name;
    b.bezelStyle = NSBezelStyleSmallSquare;
    b.tag = tag;
    return b;
}
void Confirm(NSWindow *window, NSAlert *alert, NSString *action, void (^accept)(void)) {
    [alert addButtonWithTitle:action];
    [alert addButtonWithTitle:@"Cancel"];
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(alert.window);
#endif
    [alert beginSheetModalForWindow:window
                  completionHandler:^(NSModalResponse result) {
                      if (result == NSAlertFirstButtonReturn) {
                          accept();
                      }
                  }];
}
static NSStackView *stack(NSArray<NSView *> *views, BOOL vertical) {
    NSStackView *s = [NSStackView stackViewWithViews:views];
    s.orientation =
        vertical ? NSUserInterfaceLayoutOrientationVertical : NSUserInterfaceLayoutOrientationHorizontal;
    s.alignment = vertical ? NSLayoutAttributeLeading : NSLayoutAttributeCenterY;
    s.spacing = transportGap;
    return s;
}
static void appendMetadata(NSMutableAttributedString *line, NSTextField *field, NSString *prefix,
                           NSString *value) {
    value = [value stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    if (!value.length) {
        return;
    }
    if (line.length) {
        prefix = [@"  " stringByAppendingString:prefix];
    }
    NSDictionary *style = @{NSFontAttributeName : field.font, NSForegroundColorAttributeName : field.textColor};
    [line
        appendAttributedString:[[NSAttributedString alloc] initWithString:[prefix stringByAppendingString:value]
                                                               attributes:style]];
    [line addAttribute:NSFontAttributeName
                 value:[NSFont boldSystemFontOfSize:field.font.pointSize]
                 range:NSMakeRange(line.length - value.length, value.length)];
}

static constexpr CGFloat coverSize = 48;
static constexpr NSTimeInterval coverTransition = 0.18;

/* the frame stays visible while the image layer fades between tracks. */
@interface ArtworkSlot : NSView
@end
@implementation ArtworkSlot
- (void)drawRect:(NSRect)dirty {
    [ThemeColor(@"border") setFill];
    NSFrameRectWithWidth(NSMakeRect(0, 0, coverSize, coverSize), 1);
}
@end

@implementation Browser (Player)
- (void)buildMenus {
    NSMenu *main = [NSMenu new];
    NSApp.mainMenu = main;
    NSMenu *app = submenu(main, @"musikcube");
    item(app, @"Appearance Settings…", self, @selector(showAppearance:), @",");
    item(app, @"Advanced Settings…", self, @selector(advancedSettings:));
    item(app, @"Quit musikcube", NSApp, @selector(terminate:), @"q");
    NSMenu *file = submenu(main, @"Library");
    item(file, @"Open Audio File or URL…", self, @selector(openURI:));
    item(file, @"Local Library", self, @selector(localLibrary:));
    item(file, @"Use Local Daemon", self, @selector(toggleLocalDaemon:));
    item(file, @"Connections…", self, @selector(showConnections:), @"k");
    item(file, @"Local Server Settings…", self, @selector(serverSettings:));
    item(file, @"Music Folders…", self, @selector(folders:), @"o");
    item(file, @"Rescan Library", self, @selector(rescan:));
    [file addItem:NSMenuItem.separatorItem];
    item(file, @"New Playlist…", self, @selector(newPlaylist:), @"n");
    item(file, @"New Smart Playlist…", self, @selector(newSmartPlaylist:));
    item(file, @"Edit Rules…", self, @selector(editRules:));
    item(file, @"Save as Regular Playlist…", self, @selector(saveFixedCopy:));
    item(file, @"Rename Playlist…", self, @selector(renamePlaylist:));
    item(file, @"Delete Playlist…", self, @selector(deletePlaylist:));
    [file addItem:NSMenuItem.separatorItem];
    item(file, @"Close Window", nil, @selector(performClose:), @"w");
    NSMenu *edit = submenu(main, @"Edit");
    item(edit, @"Cut", nil, @selector(cut:), @"x");
    item(edit, @"Copy", nil, @selector(copy:), @"c");
    item(edit, @"Paste", nil, @selector(paste:), @"v");
    item(edit, @"Select All", nil, @selector(selectAll:), @"a");
    item(edit, @"Find", self, @selector(find:), @"f");
    NSMenu *player = submenu(main, @"Playback");
    item(player, @"Play/Pause", self, @selector(command:), @" ", MC_PLAYBACK_TOGGLE_PAUSE);
    item(player, @"Next", self, @selector(command:), @"", MC_PLAYBACK_NEXT);
    item(player, @"Previous", self, @selector(command:), @"", MC_PLAYBACK_PREVIOUS);
    item(player, @"Audio Output…", self, @selector(configureOutput:));
    item(player, @"Equalizer…", self, @selector(showEqualizer:));
    item(player, @"Visualizers…", self, @selector(visualize:));
    NSMenu *view = submenu(main, @"View");
    for (NSString *title in @[
             @"Sources on Left", @"Sources on Right", @"Player on Top", @"Player on Bottom", @"Tabs on Top",
             @"Tabs on Bottom"
         ]) {
        item(view, title, self, @selector(positionPane:), @"", view.numberOfItems);
    }
    [view addItem:NSMenuItem.separatorItem];
    item(view, @"Zoom In", self, @selector(zoomInterface:), @"+", 1);
    item(view, @"Zoom Out", self, @selector(zoomInterface:), @"-", -1);
    item(view, @"Actual Size", self, @selector(zoomInterface:), @"0");
}
- (void)positionPane:(id)sender {
    NSInteger tag = [sender tag];
    if (tag == SourcesLeft || tag == SourcesRight) {
        [self dockSourcesOnRight:tag == SourcesRight];
    } else if (tag == TabsTop || tag == TabsBottom) {
        [self dockTabsAtBottom:tag == TabsBottom];
    } else {
        [self dockPlaybackAtTop:tag == PlaybackTop];
    }
}
- (BOOL)transportControlsFlipped {
    return [appkit::Preferences()[flipPreference] boolValue];
}
- (void)positionTransportButtons {
    /* move just the grid. the artwork and timeline keep their views and constraints. */
    [transportButtons removeFromSuperview];
    if (self.transportControlsFlipped) {
        [transportContent addArrangedSubview:transportButtons];
    } else {
        [transportContent insertArrangedSubview:transportButtons atIndex:0];
    }
}
- (void)toggleTransportControls:(id)sender {
    BOOL flipped = !self.transportControlsFlipped;
    appkit::SetPreference(flipPreference, @(flipped));
    [self positionTransportButtons];
}
- (void)buildTransport {
    /* reveal the cover at its natural size as the space beside the title opens. */
    ArtworkSlot *artSlot = [ArtworkSlot new];
    artSlot.wantsLayer = YES;
    artSlot.layer.masksToBounds = YES;
    artWidth = [artSlot.widthAnchor constraintEqualToConstant:0];
    artWidth.active = YES;
    [artSlot.heightAnchor constraintEqualToConstant:coverSize].active = YES;
    art = [CALayer layer];
    art.frame = CGRectInset(CGRectMake(0, 0, coverSize, coverSize), 1, 1);
    art.contentsGravity = kCAGravityResizeAspect;
    [artSlot.layer addSublayer:art];

    song = [NSTextField labelWithString:@"nothing playing"];
    song.lineBreakMode = NSLineBreakByTruncatingTail;
    song.font = [NSFont systemFontOfSize:titleFontSize];
    seek = [TransportSlider sliderWithValue:0 minValue:0 maxValue:1 target:self action:@selector(seek:)];
    seek.focusRingType = NSFocusRingTypeNone;
    seek.continuous = NO;
    clockLabel = [NSTextField labelWithString:@"0:00"];
    clockLabel.font = [NSFont monospacedDigitSystemFontOfSize:appkit::secondaryFontSize
                                                       weight:NSFontWeightRegular];
    durationLabel = [NSTextField labelWithString:@"0:00"];
    durationLabel.font = clockLabel.font;
    credits = [NSTextField labelWithString:@""];
    credits.lineBreakMode = NSLineBreakByTruncatingTail;
    credits.font = [NSFont systemFontOfSize:appkit::secondaryFontSize];
    credits.hidden = YES;
    NSStackView *timeline = stack(@[ clockLabel, seek, durationLabel ], NO);
    playButton =
        button(self, @"media-playback-start", @"Play or pause", @selector(command:), MC_PLAYBACK_TOGGLE_PAUSE);
    repeatButton =
        button(self, @"media-playlist-repeat", @"Repeat", @selector(command:), MC_PLAYBACK_TOGGLE_REPEAT);
    shuffleButton =
        button(self, @"media-playlist-shuffle", @"Shuffle", @selector(command:), MC_PLAYBACK_TOGGLE_SHUFFLE);
    muteButton = button(self, @"audio-volume-high", @"Mute", @selector(command:), MC_PLAYBACK_TOGGLE_MUTE);
    volume = [TransportSlider sliderWithValue:1 minValue:0 maxValue:1 target:self action:@selector(volume:)];
    [volume.widthAnchor constraintEqualToConstant:volumeWidth].active = YES;
    volume.controlSize = NSControlSizeSmall;
    volume.focusRingType = NSFocusRingTypeNone;
    volumePercent = [NSTextField labelWithString:@"100%"];
    volumePercent.font = clockLabel.font;
    volumePercent.alignment = NSTextAlignmentRight;
    /* reserve the widest percentage so volume changes don't move the slider. */
    CGFloat readoutWidth = std::max(minimumReadoutWidth, volumePercent.intrinsicContentSize.width);
    [volumePercent.widthAnchor constraintEqualToConstant:readoutWidth].active = YES;
    NSTextField *volumeLabel = [NSTextField labelWithString:@"vol:"];
    for (NSTextField *label in @[ song, credits, clockLabel, durationLabel, volumeLabel, volumePercent ]) {
        label.textColor = ThemeColor(@"foreground");
    }
    volumeLabel.font = volumePercent.font;
    volumeLabel.alignment = NSTextAlignmentRight;
    [volumeLabel.widthAnchor constraintEqualToConstant:volumeLabel.intrinsicContentSize.width].active = YES;
    NSStackView *volumeGroup = stack(@[ volumeLabel, volume, volumePercent ], NO);
    NSStackView *metadata = stack(@[ song, credits ], YES);
    metadata.spacing = 0;
    NSStackView *upper = stack(@[ metadata, volumeGroup ], NO);
    upper.distribution = NSStackViewDistributionFill;
    /* keep the timeline in place when the credits disappear. */
    [upper.heightAnchor constraintGreaterThanOrEqualToConstant:song.intrinsicContentSize.height +
                                                               credits.intrinsicContentSize.height]
        .active = YES;
    [volumeGroup.trailingAnchor constraintEqualToAnchor:upper.trailingAnchor].active = YES;
    [metadata.leadingAnchor constraintEqualToAnchor:upper.leadingAnchor].active = YES;
    [volumeGroup.leadingAnchor constraintEqualToAnchor:metadata.trailingAnchor constant:transportGap].active =
        YES;
    [song.widthAnchor constraintEqualToAnchor:metadata.widthAnchor].active = YES;
    [credits.widthAnchor constraintEqualToAnchor:metadata.widthAnchor].active = YES;
    [metadata setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView *display = stack(@[ upper, timeline ], YES);
    display.spacing = 1;
    [volumePercent.trailingAnchor constraintEqualToAnchor:durationLabel.trailingAnchor].active = YES;
    [volume.trailingAnchor constraintEqualToAnchor:volumePercent.leadingAnchor constant:-transportGap].active =
        YES;
    [volumeLabel.trailingAnchor constraintEqualToAnchor:volume.leadingAnchor constant:-transportGap].active =
        YES;
    for (NSView *row in @[ upper, timeline ]) {
        [row.widthAnchor constraintEqualToAnchor:display.widthAnchor].active = YES;
    }
    [durationLabel.widthAnchor constraintGreaterThanOrEqualToAnchor:volumePercent.widthAnchor].active = YES;
    durationLabel.alignment = NSTextAlignmentRight;
    visualizerButton =
        button(self, @"view-media-visualization", @"Show or hide visualizer", @selector(visualize:));
    NSStackView *modes = stack(@[ shuffleButton, repeatButton, muteButton, visualizerButton ], NO);
    NSStackView *actions = stack(
        @[
            button(self, @"media-skip-backward", @"Previous", @selector(command:), MC_PLAYBACK_PREVIOUS),
            playButton, button(self, @"media-playback-stop", @"Stop", @selector(command:), MC_PLAYBACK_STOP),
            button(self, @"media-skip-forward", @"Next", @selector(command:), MC_PLAYBACK_NEXT)
        ],
        NO);
    playbackControls = [@[ shuffleButton, repeatButton, muteButton, volume ]
        arrayByAddingObjectsFromArray:actions.arrangedSubviews];
    constexpr CGFloat buttonGap = 2;
    for (NSStackView *group in @[ modes, actions ]) {
        group.distribution = NSStackViewDistributionFillEqually;
        group.spacing = buttonGap;
        [group.heightAnchor constraintEqualToConstant:transportButtonHeight].active = YES;
        for (NSView *view in group.arrangedSubviews) {
            [view.heightAnchor constraintEqualToAnchor:group.heightAnchor].active = YES;
        }
    }
    transportButtons = stack(@[ modes, actions ], YES);
    transportButtons.spacing = buttonGap;
    [transportButtons.widthAnchor constraintEqualToConstant:transportButtonsWidth].active = YES;
    for (NSStackView *group in @[ modes, actions ]) {
        [group.widthAnchor constraintEqualToAnchor:transportButtons.widthAnchor].active = YES;
    }
    transportContent = stack(@[ artSlot, display ], NO);
    transportContent.distribution = NSStackViewDistributionFill;
    timeline.distribution = NSStackViewDistributionFill;
    [seek setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];

    [self positionTransportButtons];
    transportContent.spacing = transportInset;
    [transportContent setCustomSpacing:0 afterView:artSlot];
    transportContent.edgeInsets =
        NSEdgeInsetsMake(transportVerticalInset, transportInset, transportVerticalInset, transportInset);
    [transportContent.heightAnchor constraintEqualToConstant:transportHeight].active = YES;

    [display setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
}
- (LibraryBar *)buildLibraryBar {
    NSButton *equalizerTool = button(self, @"equalizer", @"Equalizer", @selector(showEqualizer:));
    equalizerTool.identifier = @"equalizerButton";
    return [[LibraryBar alloc]
        initWithTarget:self
               buttons:@[ equalizerTool, button(self, @"configure", @"Settings", @selector(settingsMenu:)) ]];
}

- (void)addLayoutMenuTo:(NSMenu *)menu {
    NSMenu *layout = submenu(menu, @"Layout");
    item(layout, @"Genre Pane", self, @selector(toggleGenres:)).state = dockView.showsGenres;
    BOOL right = dockView.sourcesRight;
    BOOL top = [appkit::Preferences()[@"PlaybackAtTop"] boolValue];
    item(layout, @"Dock Sources on Right", self, @selector(positionPane:), @"",
         right ? SourcesLeft : SourcesRight)
        .state = right;
    item(layout, @"Dock Playback at Top", self, @selector(positionPane:), @"",
         top ? PlaybackBottom : PlaybackTop)
        .state = top;
    item(layout, @"Dock Tabs at Bottom", self, @selector(positionPane:), @"",
         libraryBar.dockedAtBottom ? TabsTop : TabsBottom)
        .state = libraryBar.dockedAtBottom;
    [layout addItem:NSMenuItem.separatorItem];
    item(layout, @"Reset Layout", self, @selector(resetLayout:));
}

- (NSMenu *)settingsMenu {
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Settings"];
    item(menu, @"Audio…", self, @selector(configureOutput:));
    item(menu, @"Appearance…", self, @selector(showAppearance:), @",");
    [self addLayoutMenuTo:menu];

    [menu addItem:NSMenuItem.separatorItem];
    item(menu, @"Music Folders…", self, @selector(folders:), @"o");
    item(menu, @"Rescan Library", self, @selector(rescan:));
    item(menu, @"Stop Scan", self, @selector(cancelScan:));

    [menu addItem:NSMenuItem.separatorItem];
    item(menu, @"Connections…", self, @selector(showConnections:), @"k");
    item(menu, @"Use Local Daemon", self, @selector(toggleLocalDaemon:));
    item(menu, @"Local Server…", self, @selector(serverSettings:));

    [menu addItem:NSMenuItem.separatorItem];
    item(menu, @"Plugins…", self, @selector(plugins:));
    item(menu, @"Advanced…", self, @selector(advancedSettings:));
    item(menu, @"Activity Log", self, @selector(showActivity:));
    return menu;
}

- (BOOL)validateMenuItem:(NSMenuItem *)entry {
    SEL action = entry.action;
    if (action == @selector(command:)) {
        return playButton.enabled;
    }
    if (action == @selector(find:)) {
        return search.enabled;
    }
    if (action == @selector(newPlaylist:) || action == @selector(newSmartPlaylist:)) {
        return !editing && !smartEditor &&
               (action == @selector(newPlaylist:) ? [self canWritePlaylists] : [self canEditSmartPlaylists]);
    }
    if (action == @selector(renamePlaylist:) || action == @selector(deletePlaylist:) ||
        action == @selector(editRules:) || action == @selector(saveFixedCopy:)) {
        auto selected = [self playlistForAction:entry];
        if (editing || smartEditor || !selected || ![self canWritePlaylists]) {
            return NO;
        }
        if (action == @selector(saveFixedCopy:)) {
            return selected->kind == MC_PLAYLIST_SMART && rows.list && !rows.pending;
        }
        if (action == @selector(editRules:)) {
            return selected->kind == MC_PLAYLIST_SMART && [self canEditSmartPlaylists];
        }
        return YES;
    }
    if (entry.action == @selector(toggleLocalDaemon:)) {
        entry.state = daemonTab ? NSControlStateValueOn : NSControlStateValueOff;
        return core && !closing && !window.attachedSheet;
    }
    if (entry.action == @selector(serverSettings:)) {
        return core && !daemonTab;
    }
    if (entry.action == @selector(folders:) || entry.action == @selector(rescan:) ||
        entry.action == @selector(cancelScan:)) {
        return indexer && !daemonTab && ![self browsingRemote];
    }
    return YES;
}
- (void)settingsMenu:(NSButton *)sender {
    NSMenu *menu = [self settingsMenu];
    NSRect button = [sender.window convertRectToScreen:[sender convertRect:sender.bounds toView:nil]];
    CGFloat y = libraryBar.dockedAtBottom ? NSMaxY(button) + menu.size.height : NSMinY(button);
    NSPoint origin = NSMakePoint(NSMaxX(button) - menu.size.width, y);
    [menu popUpMenuPositioningItem:nil atLocation:origin inView:nil];
}
- (void)cancelScan:(id)sender {
    if (indexer && ![self browsingRemote]) {
        [self report:indexer->Cancel()];
    }
}
- (void)command:(id)sender {
    const auto command = (mc_playback_command)[sender tag];
    if (!playback || !playButton.enabled) {
        return;
    }
    if (command == MC_PLAYBACK_TOGGLE_PAUSE) {
        /* Stop can leave a current queue entry. only an active transport should resume it. */
        auto state = playback->State();
        if (!state) {
            return;
        }
        if (state->transport_state == MC_PLAYBACK_STOPPED) {
            [self playRow:0];
            return;
        }
    }
    const auto result = playback->Control(command);
    if (result == MC_OK && command == MC_PLAYBACK_STOP) {
        ++artVersion;
        [self displayArtwork:nil];
    }
    [self report:result];
}
- (void)seek:(NSSlider *)sender {
    if (playback && seek.enabled && sender.enabled) {
        [self report:playback->Seek(sender.doubleValue)];
    }
}
- (void)volume:(id)sender {
    if (playback && volume.enabled) {
        [self report:playback->SetVolume(volume.doubleValue)];
    }
}
- (void)displayTime:(const mc_playback_state &)playbackState {
    [miniPlayer displayTime:playbackState];
    durationLabel.stringValue = Time(playbackState.duration);
    seek.enabled = playbackState.duration > 0;
    seek.maxValue = std::max(1., playbackState.duration);
    if (seek.cell.highlighted) {
        return;
    }
    seek.doubleValue = playbackState.position;
    clockLabel.stringValue = Time(playbackState.position);
}
- (void)fadeToCover:(CGImageRef)cover {
    if (!cover && !art.contents) {
        return;
    }
    [CATransaction begin];
    [CATransaction setDisableActions:YES];
    if (AnimateWindow(window)) {
        CATransition *fade = [CATransition animation];
        fade.type = kCATransitionFade;
        fade.duration = coverTransition;
        [art addAnimation:fade forKey:kCATransition];
    }
    art.contents = (__bridge id)cover;
    [CATransaction commit];
}
- (void)displayArtwork:(NSImage *)image {
    CGImageRef cover = [image CGImageForProposedRect:nullptr context:nil hints:nil];
    [self fadeToCover:cover];

    /* only send the result of a lookup to the mini-player. clearing the
    main artwork slot during loading would flash the default colors. */
    [miniPlayer displayCover:cover];

    const CGFloat width = cover ? coverSize + transportContent.spacing : 0;
    if (artWidth.constant != width) {
        const bool animate = AnimateWindow(window);
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
            context.duration = animate ? coverTransition : 0;
            context.allowsImplicitAnimation = animate;
            artWidth.constant = width;
            [transport layoutSubtreeIfNeeded];
        }];
    }
}
- (void)displayTrack:(mc_playback_transport_state)state stream:(mc_playback_stream_state)stream {
    /* the transport can still report stopped while the first buffer fills. */
    const bool paused = state == MC_PLAYBACK_PAUSED || state == MC_PLAYBACK_PREPARED;
    const bool buffering =
        stream == MC_PLAYBACK_STREAM_BUFFERING || (stream == MC_PLAYBACK_STREAM_BUFFERED && !paused);
    const bool active = buffering || paused || state == MC_PLAYBACK_PLAYING;
    auto current = active ? playback->CurrentTrackMetadata() : std::nullopt;
    const bool loading = buffering || (active && !current);
    if (!active && (activeTrack || loadingTrack)) {
        /* the old stream can stop before its replacement starts. keep the frame open. */
        ++artVersion;
        [self fadeToCover:nullptr];
        [miniPlayer displayCover:nullptr];
    }
    if (current.has_value() != activeTrack.has_value() ||
        (current && (current->Id() != activeTrack->Id() || current->Title() != activeTrack->Title() ||
                     current->Genre() != activeTrack->Genre() || current->Artist() != activeTrack->Artist() ||
                     current->Album() != activeTrack->Album()))) {
        activeTrack = std::move(current);
        if (activeTrack) {
            NSMutableAttributedString *details = [NSMutableAttributedString new];
            appendMetadata(details, credits, @"by ", Text(activeTrack->Artist()));
            appendMetadata(details, credits, @"from the album ", Text(activeTrack->Album()));
            credits.attributedStringValue = details;
        } else {
            credits.stringValue = @"";
        }
        tracks.needsDisplay = YES;
        for (NSTableView *pane in panes) {
            pane.needsDisplay = YES;
        }
    } else if (loading == loadingTrack) {
        return;
    }

    credits.hidden = !active;
    loadingTrack = loading;
    NSMutableAttributedString *title = [NSMutableAttributedString new];
    if (activeTrack) {
        appendMetadata(title, song, loading ? @"loading " : @"now playing ", Text(activeTrack->Title()));
    }
    if (title.length) {
        song.attributedStringValue = title;
    } else {
        song.stringValue = loading ? @"Loading…" : @"nothing playing";
        song.font = [NSFont systemFontOfSize:titleFontSize];
    }
}
- (void)updateTransport {
    if (!playback || closing) {
        return;
    }
    auto playbackState = [self playbackMatchesTab] ? playback->State() : std::nullopt;
    for (NSControl *control in playbackControls) {
        control.enabled = playbackState.has_value();
    }
    const auto state = playbackState ? playbackState->transport_state : MC_PLAYBACK_STOPPED;
    BOOL playing = state == MC_PLAYBACK_PLAYING;
    [self displayTrack:state stream:playbackState ? playbackState->stream : MC_PLAYBACK_STREAM_STOPPED];
    [self setSpectrumPlaying:playing];
    if (playing && !clockTimer) {
        /* playback events report state changes. sample the position while the track plays. */
        clockTimer = [NSTimer timerWithTimeInterval:playbackTick
                                            repeats:YES
                                              block:^(NSTimer *timer) {
                                                  if (auto current = playback->State()) {
                                                      [self displayTime:*current];
                                                  }
                                              }];
        [NSRunLoop.mainRunLoop addTimer:clockTimer forMode:NSRunLoopCommonModes];
    } else if (!playing && clockTimer) {
        [clockTimer invalidate];
        clockTimer = nil;
    }
    const auto repeat = playbackState ? playbackState->repeat : MC_PLAYBACK_REPEAT_OFF;
    const bool muted = playbackState && playbackState->muted;
    playButton.state = state != MC_PLAYBACK_STOPPED;
    playButton.image = ThemeIcon(playing ? @"media-playback-pause" : @"media-playback-start");
    shuffleButton.state = playbackState && playbackState->shuffled;
    repeatButton.state = repeat != MC_PLAYBACK_REPEAT_OFF;
    repeatButton.image = ThemeIcon(repeat == MC_PLAYBACK_REPEAT_TRACK ? @"media-playlist-repeat-song"
                                                                      : @"media-playlist-repeat");
    if (miniPlayer) {
        [miniPlayer displayTrack:activeTrack ? &*activeTrack : nullptr
                         loading:loadingTrack
                           state:playbackState ? &*playbackState : nullptr];
    }
    muteButton.state = muted;
    muteButton.image = ThemeIcon(muted ? @"audio-volume-muted" : @"audio-volume-high");
    if (!playbackState) {
        seek.enabled = NO;
        seek.doubleValue = 0;
        clockLabel.stringValue = durationLabel.stringValue = @"0:00";
        volume.doubleValue = 0;
        volumePercent.stringValue = @"—";
        return;
    }
    volume.doubleValue = playbackState->volume;
    volumePercent.stringValue = [NSString stringWithFormat:@"%.0f%%", playbackState->volume * 100];
    [self displayTime:*playbackState];
}
- (void)updateArt {
    const auto token = ++artVersion;
    if (!playback || closing || (!activeTrack && !loadingTrack)) {
        return;
    }
    /* gapless changes can skip the stopped state entirely. */
    [self fadeToCover:nullptr];
    try {
        auto ref = playback->CurrentTrack();
        if (!ref) {
            [self displayArtwork:nil];
            return;
        }
        auto trackLibrary = std::make_shared<api::Library>(ref->GetLibrary());
        ref->Read(*core, {MC_TRACK_FIELD_THUMBNAIL_ID},
                  [self, trackLibrary, token](mc_result r, api::TrackPage page, std::string_view) {
                      if (closing || token != artVersion) {
                          return;
                      }
                      if (r != MC_OK || !page.Size()) {
                          [self displayArtwork:nil];
                          return;
                      }
                      auto value = page.Track(0).Value(MC_TRACK_FIELD_THUMBNAIL_ID);
                      int64_t id = 0;
                      if (value.empty() ||
                          std::from_chars(value.data(), value.data() + value.size(), id).ec != std::errc{} ||
                          id <= 0) {
                          [self displayArtwork:nil];
                          return;
                      }
                      struct Read {
                          Browser *owner;
                          uint64_t token;
                      };
                      auto state = std::make_unique<Read>(Read{self, token});
                      mc_request_id request = 0;
                      r = mc_library_read_thumbnail_async(
                          core->Get(), trackLibrary->Get(), id,
                          [](mc_result result, mc_byte_view bytes, const mc_error *, void *user) {
                              std::unique_ptr<Read> read(static_cast<Read *>(user));
                              if (read->owner->closing || read->owner->artVersion != read->token) {
                                  return;
                              }
                              NSImage *image = nil;
                              if (result == MC_OK && bytes.length && bytes.length <= maximumArtworkBytes) {
                                  image = [[NSImage alloc] initWithData:[NSData dataWithBytes:bytes.data
                                                                                       length:bytes.length]];
                              }
                              [read->owner displayArtwork:image];
                          },
                          state.get(), &request);
                      if (r == MC_OK) {
                          state.release();
                      } else {
                          [self displayArtwork:nil];
                      }
                  });
    } catch (const api::Error &error) {
        [self displayArtwork:nil];
        [self report:error.Result()];
    }
}
- (void)rescan:(id)sender {
    if (indexer && ![self browsingRemote]) {
        [self report:indexer->Schedule(MC_INDEXER_SCAN_LOCAL)];
    }
}
- (void)folders:(id)sender {
    [self librarySettings:sender];
}
- (void)addFolders:(id)sender {
    NSOpenPanel *panel = NSOpenPanel.openPanel;
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.allowsMultipleSelection = YES;
    [panel beginSheetModalForWindow:settingsPanel.visible ? settingsPanel : window
                  completionHandler:^(NSModalResponse r) {
                      if (r != NSModalResponseOK || [self browsingRemote]) {
                          return;
                      }
                      for (NSURL *url in panel.URLs) {
                          [self report:indexer->AddPath(url.fileSystemRepresentation)];
                      }
                      [self rescan:nil];
                      if (settingsPanel.visible && [settingsPanel.title isEqual:@"Library Settings"]) {
                          [self librarySettings:nil];
                      }
                  }];
}
- (void)visualize:(id)sender {
    bool visible = false;
    mc_result result = mc_visualizer_is_visible(core->Get(), &visible);
    if (result == MC_OK && visible) {
        result = api::HideVisualizer(*core);
    } else if (result == MC_OK) {
        auto names = api::ListVisualizers(*core);
        if (names.empty()) {
            [self presentError:@"No visualizer installed"];
            return;
        }
        NSString *saved = appkit::Preferences()[@"Visualizer"];
        auto it =
            std::find_if(names.begin(), names.end(), [&](auto &name) { return [Text(name) isEqual:saved]; });
        result = api::ShowVisualizer(*core, it == names.end() ? 0 : it - names.begin());
    }
    [self report:result];
    if (result == MC_OK) {
        [visualizerTimer invalidate];
        visualizerTimer = nil;
        visualizerButton.state = !visible;
        if (!visible) {
            /* the plugin window can close itself. check its visibility only while it is open. */
            visualizerTimer = [NSTimer
                timerWithTimeInterval:visualizerCheckInterval
                              repeats:YES
                                block:^(NSTimer *timer) {
                                    bool open = false;
                                    if (mc_visualizer_is_visible(core->Get(), &open) == MC_OK && !open) {
                                        visualizerButton.state = NSControlStateValueOff;
                                        [timer invalidate];
                                        visualizerTimer = nil;
                                    }
                                }];
            [NSRunLoop.mainRunLoop addTimer:visualizerTimer forMode:NSRunLoopCommonModes];
        }
    }
}
@end
