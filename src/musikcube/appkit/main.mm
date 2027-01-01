#import "Browser.h"

namespace {
constexpr CGFloat ratingSlotMaxWidth = 14;
constexpr NSTimeInterval scrollIdleDelay = 0.65;
/* center the 15-point line in the full row. vertical cell spacing leaves a gap below the text. */
constexpr CGFloat rowHeight = 21;
constexpr NSSize cellSpacing = {4, 0};
constexpr CGFloat columnMinWidth = 42;
constexpr CGFloat initialSidebarWidth = 150, initialCategoryWidth = 180;
constexpr CGFloat titleWidth = 232, albumWidth = 147, artistWidth = 146;
constexpr CGFloat genreWidth = 78, ratingWidth = 67, durationWidth = 52;
constexpr CGFloat zoomIncrement = 0.1;
constexpr NSInteger minimumZoomStep = -3, maximumZoomStep = 5;
constexpr CGFloat summaryHeight = 26;
constexpr CGFloat offlineMargin = 24, reconnectSpacing = 14;
constexpr NSRect initialFrame = {{100, 100}, {1002, 650}};
constexpr NSSize minimumWindowSize = {660, 400};
constexpr NSSize initialTableSize = {220, 200};
} // namespace

@interface FrameStack : NSStackView
@end
@implementation FrameStack
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    [self setNeedsDisplay:YES];
    for (NSView *child in self.subviews) {
        [child setNeedsDisplay:YES];
    }
}
@end

@interface CenteredListCell : NSTextFieldCell
@end
@implementation CenteredListCell
- (void)drawInteriorWithFrame:(NSRect)frame inView:(NSView *)view {
    CGFloat height = std::min(NSHeight(frame), ceil(self.cellSize.height));
    frame.origin.y = floor(NSMidY(frame) - height / 2);
    frame.size.height = height;
    [super drawInteriorWithFrame:frame inView:view];
}
@end

static CGFloat ratingSlotWidth(NSRect frame) {
    return std::min(ratingSlotMaxWidth, NSWidth(frame) / MC_TRACK_RATING_MAX);
}

@interface RatingCell : NSTextFieldCell
@end
@implementation RatingCell
- (void)drawInteriorWithFrame:(NSRect)frame inView:(NSView *)view {
    NSAttributedString *value = self.attributedStringValue;
    CGFloat width = ratingSlotWidth(frame);
    for (NSUInteger i = 0; i < value.length; ++i) {
        NSAttributedString *glyph = [value attributedSubstringFromRange:NSMakeRange(i, 1)];
        NSSize size = glyph.size;
        [glyph drawAtPoint:NSMakePoint(NSMinX(frame) + (i + 0.5) * width - size.width / 2,
                                       NSMidY(frame) - size.height / 2)];
    }
}
@end

@interface TrackScrollView : NSScrollView {
    NSTrackingArea *pointerArea;
    BOOL pointerInside, interacting;
}
- (void)noteInteraction;
@end
@implementation TrackScrollView
- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
    [center removeObserver:self name:NSWindowDidBecomeKeyNotification object:nil];
    [center removeObserver:self name:NSWindowDidResignKeyNotification object:nil];
    if (self.window) {
        for (NSString *name in @[ NSWindowDidBecomeKeyNotification, NSWindowDidResignKeyNotification ]) {
            [center addObserver:self selector:@selector(windowFocusChanged:) name:name object:self.window];
        }
    }
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (pointerArea) {
        [self removeTrackingArea:pointerArea];
    }
    pointerArea = [[NSTrackingArea alloc]
        initWithRect:NSZeroRect
             options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp | NSTrackingInVisibleRect
               owner:self
            userInfo:nil];
    [self addTrackingArea:pointerArea];
}
- (void)updateScroller {
    BOOL enabled = pointerInside || interacting;
    if (self.hasHorizontalScroller != enabled) {
        self.hasHorizontalScroller = enabled;
    }
}
- (void)windowFocusChanged:(NSNotification *)note {
    pointerInside =
        self.window.keyWindow && NSPointInRect([self convertPoint:self.window.mouseLocationOutsideOfEventStream
                                                         fromView:nil],
                                               self.bounds);
    if (!self.window.keyWindow) {
        interacting = NO;
    }
    [self updateScroller];
}
- (void)mouseEntered:(NSEvent *)event {
    pointerInside = YES;
    [self updateScroller];
}
- (void)mouseExited:(NSEvent *)event {
    pointerInside = NO;
    [self updateScroller];
}
- (void)endInteraction {
    interacting = NO;
    [self updateScroller];
}
- (void)noteInteraction {
    interacting = YES;
    [self updateScroller];
    [NSObject cancelPreviousPerformRequestsWithTarget:self selector:@selector(endInteraction) object:nil];
    [self performSelector:@selector(endInteraction)
               withObject:nil
               afterDelay:scrollIdleDelay
                  inModes:@[ NSRunLoopCommonModes ]];
}
- (void)scrollWheel:(NSEvent *)event {
    [self noteInteraction];
    [super scrollWheel:event];
}
@end

@interface TrackHeaderCell : NSTableHeaderCell
@end
@implementation TrackHeaderCell
- (void)drawWithFrame:(NSRect)frame inView:(NSView *)view {
    /* AppKit draws an inset separator over the fill. cover its transparent ends too. */
    [ListHeaderColor(ListHeader::Track) setFill];
    NSRectFill(frame);
    [super drawWithFrame:frame inView:view];
}
@end

static void drawPlaceholder(NSString *column, NSInteger index, NSRect frame, NSColor *text) {
    /* stable widths keep partially loaded pages from flickering during redraws. */
    CGFloat width;
    BOOL duration = [column isEqual:@"Time"];
    if ([column isEqual:@"#"]) {
        width = 14;
    } else if ([column isEqual:@"Rating"]) {
        width = 52;
    } else if (duration) {
        width = 35;
    } else if ([column isEqual:@"Title"]) {
        width = 48 + index % 7 * 9;
    } else if ([column isEqual:@"Artist"]) {
        width = 26 + (index + 2) % 5 * 8;
    } else {
        width = 30 + (index + 4) % 5 * 9;
    }
    constexpr CGFloat height = 5, inset = 2;
    width = std::min(width, NSWidth(frame) - 2 * inset);
    if (width <= 0) {
        return;
    }
    CGFloat x = duration ? NSMaxX(frame) - width - inset : NSMinX(frame) + inset;
    NSRect pill = NSMakeRect(x, floor(NSMidY(frame) - height / 2), width, height);
    [[text colorWithAlphaComponent:0.25] setFill];
    [[NSBezierPath bezierPathWithRoundedRect:pill xRadius:height / 2 yRadius:height / 2] fill];
}

@interface CategoryHeaderCorner : NSView
@end

@implementation CategoryHeaderCorner
- (void)drawRect:(NSRect)dirty {
    [ListHeaderColor(ListHeader::Category) setFill];
    NSRectFill(self.bounds);
}
@end

@implementation ListTable {
    CategoryHeaderCorner *categoryCorner;
    std::optional<NSInteger> rangeAnchor;
    BOOL remapped;
}

- (void)deselectAll:(id)sender {
    rangeAnchor.reset();
    remapped = NO;
    [super deselectAll:sender];
}

- (NSInteger)selectionAnchor {
    return rangeAnchor && [self isRowSelected:*rangeAnchor] ? *rangeAnchor : self.selectedRow;
}

- (void)restoreSelection:(NSIndexSet *)selection lead:(NSInteger)lead anchor:(NSInteger)anchor {
    /* AppKit exposes the last selected row but has no setter for the Shift-click anchor. */
    NSMutableIndexSet *others = [selection mutableCopy];
    [others removeIndex:lead];
    if (others.count) {
        [self selectRowIndexes:others byExtendingSelection:NO];
    }
    [self selectRowIndexes:[NSIndexSet indexSetWithIndex:lead] byExtendingSelection:others.count > 0];
    rangeAnchor = anchor;
    remapped = YES;
}

- (NSView *)cornerView {
    /* let AppKit decide when the scrollbar needs a corner. installing one
    unconditionally covers the end of the header with overlay scrollbars. */
    NSView *corner = [super cornerView];
    if (!corner || self.numberOfColumns != 1) {
        return corner;
    }
    if (!categoryCorner) {
        categoryCorner = [CategoryHeaderCorner new];
    }
    return categoryCorner;
}

- (void)drawRow:(NSInteger)row clipRect:(NSRect)clip {
    /* playback takes precedence over selection without changing the selected rows. */
    BOOL playing = [(Browser *)self.dataSource isPlayingRow:row inTable:self];
    BOOL category = self.numberOfColumns == 1;
    BOOL selected = (!category || row != 0) && [self isRowSelected:row];
    NSString *surface = !category && row % 2 ? @"surfaceAlt" : @"surface";
    /* resolve the library and read the cached metadata once for the entire row. */
    auto track = category ? TrackRow{} : [(Browser *)self.dataSource trackRow:row];
    NSColor *background = ThemeColor(playing ? @"playing" : selected ? @"selection" : surface);
    bool unavailable = track.Unavailable();
    if (unavailable && !playing && !selected) {
        background = [background blendedColorWithFraction:.14 ofColor:NSColor.systemRedColor] ?: background;
    }
    [background setFill];
    NSColor *text = ThemeColor(playing ? @"playingText" : selected ? @"selectionText" : @"foreground");
    NSRect rect = [self rectOfRow:row];
    NSRectFill(rect);
    if (playing && selected) {
        [ThemeColor(@"playingText") setFill];
        NSFrameRectWithWidth(rect, 1);
    }
    for (NSInteger column = 0; column < self.numberOfColumns; ++column) {
        NSRect frame = [self frameOfCellAtColumn:column row:row];
        if (!NSIntersectsRect(frame, clip)) {
            continue;
        }
        NSTableColumn *field = self.tableColumns[column];
        id value = category ? [self.dataSource tableView:self objectValueForTableColumn:field row:row]
                            : track.Value(field.identifier);
        /* keep the library name visible. disconnected rows have a text fallback for accessibility. */
        bool loading = category ? row > 0 : !track.item;
        bool placeholder =
            unavailable ? ![field.identifier isEqual:@"Library"] : loading && [value isEqual:@""];
        if (placeholder) {
            drawPlaceholder(field.identifier, row, frame, text);
            continue;
        }
        NSTextFieldCell *cell = [field.dataCell copy];
        cell.objectValue = value;
        if (category) {
            [self.delegate tableView:self willDisplayCell:cell forTableColumn:field row:row];
        }
        if (playing) {
            cell.font = [NSFont boldSystemFontOfSize:cell.font.pointSize];
        }
        cell.highlighted = NO;
        cell.backgroundStyle = NSBackgroundStyleNormal;
        cell.textColor = text;
        [cell drawWithFrame:frame inView:self];
    }
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    NSInteger column = [self columnAtPoint:point], row = [self rowAtPoint:point];
    /* All is an action. handle the click before AppKit starts tracking a selection. */
    if (row == 0 && !(event.modifierFlags & NSEventModifierFlagControl) &&
        [(Browser *)self.dataSource resetFiltersFromCategory:self])
    {
        [self.window makeFirstResponder:self];
        return;
    }
    if (row >= 0 && column >= 0 && [self.tableColumns[column].identifier isEqual:@"Rating"] &&
        !(event.modifierFlags & NSEventModifierFlagControl)) {
        NSRect frame = [self frameOfCellAtColumn:column row:row];
        CGFloat width = ratingSlotWidth(frame);
        CGFloat offset = point.x - NSMinX(frame);
        if (event.clickCount == 1 && offset >= 0 && offset < MC_TRACK_RATING_MAX * width) {
            [(Browser *)self.dataSource clickRating:1 + NSInteger(offset / width) row:row];
        }
        return;
    }
    const bool extend = (event.modifierFlags & NSEventModifierFlagShift) &&
        !(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl));
    const auto anchor = self.selectionAnchor;
    if (remapped && extend && row >= 0 && anchor >= 0) {
        [self.window makeFirstResponder:self];
        auto range = NSMakeRange(std::min(anchor, row), std::abs(anchor - row) + 1);
        [self restoreSelection:[NSIndexSet indexSetWithIndexesInRange:range] lead:row anchor:anchor];
        return;
    }
    remapped = NO;
    [super mouseDown:event];
    if (extend && anchor >= 0) {
        rangeAnchor = anchor;
    } else {
        rangeAnchor.reset();
    }
}
- (void)keyDown:(NSEvent *)event {
    if ([self.enclosingScrollView isKindOfClass:TrackScrollView.class]) {
        [(TrackScrollView *)self.enclosingScrollView noteInteraction];
        Browser *app = (Browser *)self.dataSource;
        NSString *key = event.charactersIgnoringModifiers;
        if (!(event.modifierFlags &
              (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption))) {
            if ([key isEqual:@"\x7f"] || [key isEqual:@"\b"] ||
                (key.length == 1 && [key characterAtIndex:0] == NSDeleteFunctionKey)) {
                [app removeRows:nil];
                return;
            }
            if ([key isEqual:@"\r"] || [key isEqual:@"\x03"]) {
                [app playSelection:nil];
                return;
            }
        }
    }
    if (![(Browser *)self.dataSource handleCategoryKeyInTable:self event:event]) {
        NSInteger before = self.selectedRow;
        NSInteger anchor = self.selectionAnchor;
        [super keyDown:event];
        if (self.selectedRow != before) {
            if ((event.modifierFlags & NSEventModifierFlagShift) && anchor >= 0) {
                rangeAnchor = anchor;
            } else {
                rangeAnchor.reset();
                remapped = NO;
            }
        }
    }
}
@end

@interface LibrarySearchCell : NSSearchFieldCell
@end

@implementation LibrarySearchCell
- (NSRect)searchTextRectForBounds:(NSRect)bounds {
    NSRect rect = [super searchTextRectForBounds:bounds];
    if (!self.bezeled) {
        /* match the rounded bezel's text inset so the prompt stays put when focused. */
        rect = NSInsetRect(rect, -4, 0);
        CGFloat height = ceil(self.font.ascender - self.font.descender + self.font.leading);
        rect.origin.y = floor(NSMidY(bounds) - height / 2);
        rect.size.height = height;
    }
    return rect;
}
@end

@interface LibrarySearch : NSSearchField
@end

@implementation LibrarySearch
+ (Class)cellClass {
    return LibrarySearchCell.class;
}
/* the sidebar owns the prompt underneath the field. invalidate it when editing starts or the query clears. */
- (void)setBezeled:(BOOL)bezeled {
    [super setBezeled:bezeled];
    [self.superview setNeedsDisplayInRect:self.frame];
}
- (void)setStringValue:(NSString *)value {
    [super setStringValue:value];
    [self.superview setNeedsDisplayInRect:self.frame];
}
- (void)drawRect:(NSRect)dirtyRect {
    if ([(Browser *)self.delegate showsSearchPrompt]) {
        return;
    }
    if (!self.bezeled) {
        appkit::ControlStyle::current().drawAcceptedSearch(self.bounds);
    }
    [super drawRect:dirtyRect];
}
- (BOOL)performKeyEquivalent:(NSEvent *)event {
    /* let the field editor handle Escape before the native search field can just clear the text. */
    if (self.currentEditor && [event.characters isEqual:@"\e"] &&
        !(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl |
                                 NSEventModifierFlagOption | NSEventModifierFlagShift))) {
        [self.currentEditor doCommandBySelector:@selector(cancelOperation:)];
        return YES;
    }
    return [super performKeyEquivalent:event];
}
- (BOOL)becomeFirstResponder {
    [(Browser *)self.delegate prepareForSearch];
    self.bezeled = YES;
    BOOL accepted = [super becomeFirstResponder];
    if (!accepted) {
        self.bezeled = NO;
    }
    return accepted;
}
- (void)mouseDown:(NSEvent *)event {
    /* clicking inside the field can start editing directly through the field editor. */
    [(Browser *)self.delegate prepareForSearch];
    self.bezeled = YES;
    [super mouseDown:event];
    if (!self.currentEditor) {
        self.bezeled = NO;
    }
}
- (void)textDidEndEditing:(NSNotification *)note {
    self.bezeled = NO;
    [super textDidEndEditing:note];
}
@end

static NSScrollView *tablePane(Browser *app, NSArray<NSString *> *headers, NSArray<NSNumber *> *widths) {
    Class tableClass = [headers.firstObject isEqual:@"Sources"] ? SourceTable.class : ListTable.class;
    NSTableView *table = [[tableClass alloc] initWithFrame:NSRect{NSZeroPoint, initialTableSize}];
    table.focusRingType = NSFocusRingTypeNone;
    table.style = NSTableViewStylePlain;
    table.rowHeight = rowHeight;
    table.intercellSpacing = cellSpacing;
    table.delegate = app;
    table.dataSource = app;
    table.backgroundColor = ThemeColor(@"surface");
    table.selectionHighlightStyle = NSTableViewSelectionHighlightStyleNone;
    table.allowsMultipleSelection = YES;
    table.allowsColumnResizing = YES;
    table.columnAutoresizingStyle =
        headers.count > 1 ? NSTableViewNoColumnAutoresizing : NSTableViewFirstColumnOnlyAutoresizingStyle;
    table.usesAutomaticRowHeights = NO;
    for (NSUInteger i = 0; i < headers.count; ++i) {
        NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:headers[i]];
        Class cellClass = [headers[i] isEqual:@"Rating"] ? RatingCell.class : CenteredListCell.class;
        NSTextFieldCell *cell = [[cellClass alloc] initTextCell:@""];
        cell.font = [NSFont systemFontOfSize:appkit::bodyFontSize];
        cell.lineBreakMode = NSLineBreakByTruncatingTail;
        cell.usesSingleLineMode = YES;
        column.dataCell = cell;
        column.title = headers[i];
        column.minWidth = columnMinWidth;
        column.width = std::max(widths[i].doubleValue, ceil(column.headerCell.cellSize.width));
        [table addTableColumn:column];
    }
    Class scrollClass = headers.count > 1 ? TrackScrollView.class : NSScrollView.class;
    NSScrollView *scroll = [[scrollClass alloc] initWithFrame:table.frame];
    scroll.borderType = NSNoBorder;
    scroll.backgroundColor = table.backgroundColor;
    scroll.documentView = table;
    scroll.hasVerticalScroller = YES;
    scroll.focusRingType = NSFocusRingTypeNone;
    scroll.hasHorizontalScroller = NO;

    scroll.autohidesScrollers = YES;
    return scroll;
}

/* keep the controls in place when the effect changes. the backdrop travels
with its pane when the user drags it into a separate window. */
static NSVisualEffectView *addBackdrop(NSView *pane, NSView *content, NSString *colorKey) {
    NSVisualEffectView *backdrop = GlassBackdrop(pane.bounds, colorKey);
    [pane addSubview:backdrop];

    content.translatesAutoresizingMaskIntoConstraints = NO;
    [pane addSubview:content];
    [NSLayoutConstraint activateConstraints:@[
        [content.leadingAnchor constraintEqualToAnchor:pane.leadingAnchor],
        [content.trailingAnchor constraintEqualToAnchor:pane.trailingAnchor],
        [content.topAnchor constraintEqualToAnchor:pane.topAnchor],
        [content.bottomAnchor constraintEqualToAnchor:pane.bottomAnchor]
    ]];
    return backdrop;
}

@interface ScaledContent : NSView
@property(nonatomic) NSInteger zoomStep;
@property(nonatomic, strong) NSLayoutConstraint *documentWidth;
@property(nonatomic, strong) NSLayoutConstraint *documentHeight;
@end

@implementation ScaledContent
- (void)setFrameSize:(NSSize)size {
    [super setFrameSize:size];
    CGFloat scale = 1 + _zoomStep * zoomIncrement;
    [self setBoundsSize:NSMakeSize(size.width / scale, size.height / scale)];
    self.documentWidth.constant = NSWidth(self.bounds);
    self.documentHeight.constant = NSHeight(self.bounds);
}
- (void)setZoomStep:(NSInteger)step {
    _zoomStep = std::clamp(step, minimumZoomStep, maximumZoomStep);
    [self setFrameSize:self.frame.size];
}
@end

@implementation Browser (Window)
- (void)zoomInterface:(NSMenuItem *)sender {
    ScaledContent *content = (ScaledContent *)window.contentView;
    NSSize logicalSize = content.bounds.size;
    content.zoomStep = sender.tag ? content.zoomStep + sender.tag : 0;
    if (!(window.styleMask & NSWindowStyleMaskFullScreen)) {
        CGFloat scale = 1 + content.zoomStep * zoomIncrement;
        NSRect target = [window frameRectForContentRect:NSMakeRect(0, 0, round(logicalSize.width * scale),
                                                                   round(logicalSize.height * scale))];
        NSScreen *screen = window.screen ?: NSScreen.mainScreen;
        NSRect available = screen.visibleFrame;
        target.size.width = std::clamp(target.size.width, std::min(window.minSize.width, NSWidth(available)),
                                       NSWidth(available));
        target.size.height = std::clamp(
            target.size.height, std::min(window.minSize.height, NSHeight(available)), NSHeight(available));
        target.origin.x =
            std::clamp(NSMinX(window.frame), NSMinX(available), NSMaxX(available) - NSWidth(target));
        target.origin.y = std::clamp(NSMaxY(window.frame) - NSHeight(target), NSMinY(available),
                                     NSMaxY(available) - NSHeight(target));
        [window setFrame:target display:YES];
    }
    appkit::SetPreference(@"ZoomStep", @(content.zoomStep));
}
- (void)buildWindow {
    window = [[NSWindow alloc] initWithContentRect:initialFrame
                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                   NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                           backing:NSBackingStoreBuffered
                                             defer:NO];
    /* the browser still needs the frame after closing the last window triggers quit. */
    window.releasedWhenClosed = NO;
    /* the close animation would stall while audio fades on exit. */
    window.animationBehavior = NSWindowAnimationBehaviorNone;
    window.delegate = self;
    window.title = @"musikcube";
    window.backgroundColor = ThemeColor(@"background");
    window.minSize = minimumWindowSize;
    NSString *savedFrame = appkit::Preferences()[@"WindowFrame"];
    if (savedFrame.length) {
        [window setFrameFromString:savedFrame];
    }
    root = [FrameStack new];
    root.orientation = NSUserInterfaceLayoutOrientationVertical;
    root.alignment = NSLayoutAttributeLeading;
    root.spacing = 0;
    root.distribution = NSStackViewDistributionFill;
    root.detachesHiddenViews = NO;
    ScaledContent *content = [[ScaledContent alloc] initWithFrame:window.contentView.bounds];
    window.contentView = content;
    root.frame = content.bounds;
    root.translatesAutoresizingMaskIntoConstraints = NO;
    [content addSubview:root];
    content.documentWidth = [root.widthAnchor constraintEqualToConstant:NSWidth(content.bounds)];
    content.documentHeight = [root.heightAnchor constraintEqualToConstant:NSHeight(content.bounds)];
    [NSLayoutConstraint activateConstraints:@[
        content.documentWidth, content.documentHeight,
        [root.leadingAnchor constraintEqualToAnchor:content.leadingAnchor],
        [root.bottomAnchor constraintEqualToAnchor:content.bottomAnchor]
    ]];
    content.zoomStep = [appkit::Preferences()[@"ZoomStep"] integerValue];
    [self buildTransport];
    transport = [NSView new];
    playbackBackdrop = addBackdrop(transport, transportContent, @"background");

    libraryBar = [self buildLibraryBar];
    NSView *tabPane = [NSView new];
    tabBackdrop = addBackdrop(tabPane, libraryBar, @"tabStrip");
    [root addArrangedSubview:tabPane];
    [tabPane.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;

    dockView = [DockView new];
    [root addArrangedSubview:dockView];
    [root addArrangedSubview:transport];
    [transport.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
    [dockView setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];
    [dockView.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
    /* keep the message in the library's space as the transport moves or the window resizes. */
    connectionMessage = [NSTextField wrappingLabelWithString:@""];
    connectionMessage.selectable = NO;
    connectionMessage.identifier = @"connectionMessage";
    connectionMessage.hidden = YES;
    connectionMessage.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:connectionMessage];

    reconnectButton = [NSButton buttonWithTitle:@"Reconnect" target:self action:@selector(reconnect:)];
    reconnectButton.identifier = @"reconnectButton";
    reconnectButton.hidden = YES;
    editConnectionButton = [NSButton buttonWithTitle:@"Edit Connection…"
                                              target:self
                                              action:@selector(showRemoteLibraries:)];
    editConnectionButton.identifier = @"editConnectionButton";
    editConnectionButton.hidden = YES;
    NSStackView *actions = [NSStackView stackViewWithViews:@[ reconnectButton, editConnectionButton ]];
    actions.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    actions.translatesAutoresizingMaskIntoConstraints = NO;
    [root addSubview:actions];
    [NSLayoutConstraint activateConstraints:@[
        [connectionMessage.centerXAnchor constraintEqualToAnchor:dockView.centerXAnchor],
        [connectionMessage.centerYAnchor constraintEqualToAnchor:dockView.centerYAnchor],
        [connectionMessage.widthAnchor constraintEqualToAnchor:dockView.widthAnchor
                                                      constant:-2 * offlineMargin],
        [actions.centerXAnchor constraintEqualToAnchor:connectionMessage.centerXAnchor],
        [actions.topAnchor constraintEqualToAnchor:connectionMessage.bottomAnchor constant:reconnectSpacing]
    ]];

    NSScrollView *side = tablePane(self, @[ @"Sources" ], @[ @(initialSidebarWidth) ]);
    sidebar = (SourceTable *)side.documentView;
    sidebar.rowHeight = appkit::sidebarRowHeight;
    sidebar.delegate = sidebar;
    sidebar.intercellSpacing = NSZeroSize;
    sidebar.allowsMultipleSelection = NO;
    sidebar.usesAlternatingRowBackgroundColors = NO;
    sideView = [[NSView alloc] initWithFrame:side.frame];
    sidebarBackdrop = addBackdrop(sideView, side, @"background");
    search = [LibrarySearch new];
    search.placeholderString = @"Search...";
    search.delegate = self;
    search.controlSize = NSControlSizeRegular;
    search.bezelStyle = NSTextFieldRoundedBezel;
    search.bezeled = NO;
    search.autoresizingMask = NSViewWidthSizable;
    [sidebar addSubview:search];
    NSMutableArray *tables = [NSMutableArray array], *scrollViews = [NSMutableArray array];
    for (NSString *name in @[ @"Genre", @"Artist", @"Album" ]) {
        NSScrollView *view = tablePane(self, @[ name ], @[ @(initialCategoryWidth) ]);
        [tables addObject:view.documentView];
        [scrollViews addObject:view];
    }
    panes = tables;
    NSScrollView *list =
        tablePane(self, @[ @"#", @"Title", @"Library", @"Album", @"Artist", @"Genre", @"Rating", @"Time" ], @[
            @(columnMinWidth), @(titleWidth), @(genreWidth), @(albumWidth), @(artistWidth), @(genreWidth),
            @(ratingWidth), @(durationWidth)
        ]);
    /* keep the scroll edge effect from clearing the status strip above the list. */
    list.clipsToBounds = YES;
    tracks = list.documentView;
    tracks.allowsColumnReordering = YES;
    NSInteger position = 0;
    for (NSDictionary *saved in appkit::Preferences()[@"TrackColumns"]) {
        NSInteger index = [tracks columnWithIdentifier:saved[@"Identifier"]];
        if (index < position) {
            continue;
        }
        NSTableColumn *column = tracks.tableColumns[index];
        column.width = std::clamp([saved[@"Width"] doubleValue], column.minWidth, column.maxWidth);
        [tracks moveColumn:index toColumn:position++];
    }
    [tracks tableColumnWithIdentifier:@"Library"].hidden = YES;
    tracks.target = self;
    tracks.doubleAction = @selector(playSelection:);
    for (NSTableColumn *column in tracks.tableColumns) {
        TrackHeaderCell *header = [[TrackHeaderCell alloc] initTextCell:column.title];
        header.attributedStringValue = [[NSAttributedString alloc]
            initWithString:column.title
                attributes:@{NSForegroundColorAttributeName : ThemeColor(@"foreground")}];
        if ([column.identifier isEqual:@"Time"]) {
            header.alignment = NSTextAlignmentRight;
            [column.dataCell setAlignment:NSTextAlignmentRight];
        }
        column.headerCell = header;
        column.sortDescriptorPrototype = [NSSortDescriptor sortDescriptorWithKey:column.identifier
                                                                       ascending:YES];
    }
    NSStackView *trackPane = [NSStackView new];
    trackPane.orientation = NSUserInterfaceLayoutOrientationVertical;
    trackPane.distribution = NSStackViewDistributionFill;
    trackPane.spacing = 0;
    status = [NSTextField labelWithString:@"Opening library…"];
    status.textColor = ThemeColor(@"foreground");
    status.alignment = NSTextAlignmentCenter;
    status.font = [NSFont systemFontOfSize:appkit::bodyFontSize weight:NSFontWeightMedium];
    summaryPanel = [NSView new];
    summaryBackdrop = GlassBackdrop(summaryPanel.bounds, @"background");
    [summaryPanel addSubview:summaryBackdrop];

    status.translatesAutoresizingMaskIntoConstraints = NO;
    [summaryPanel addSubview:status];
    [status.centerXAnchor constraintEqualToAnchor:summaryPanel.centerXAnchor].active = YES;
    [status.centerYAnchor constraintEqualToAnchor:summaryPanel.centerYAnchor].active = YES;
    [summaryPanel.heightAnchor constraintEqualToConstant:summaryHeight].active = YES;
    [trackPane addArrangedSubview:summaryPanel];
    [summaryPanel.widthAnchor constraintEqualToAnchor:trackPane.widthAnchor].active = YES;
    [trackPane addArrangedSubview:list];
    [list.widthAnchor constraintEqualToAnchor:trackPane.widthAnchor].active = YES;
    [dockView configureSources:sideView categories:scrollViews tracks:trackPane];
    list.contentView.postsBoundsChangedNotifications = YES;
    [[NSNotificationCenter defaultCenter] addObserver:self
                                             selector:@selector(viewportChanged:)
                                                 name:NSViewBoundsDidChangeNotification
                                               object:list.contentView];
    [self applyLiquidGlass];
}
- (void)viewportChanged:(NSNotification *)note {
    [rows updateViewport];
}
@end

#ifndef APPKIT_TEST
int main(int argc, const char **argv) {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        Browser *__attribute__((objc_precise_lifetime)) delegate = [Browser new];
        app.delegate = delegate;
        [app run];
        (void)delegate;
    }
    return 0;
}
#endif
