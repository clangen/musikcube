#import "Browser.h"
#include "ScanIndicator.h"
#import <QuartzCore/QuartzCore.h>
#include <algorithm>
#include <cmath>
#include <numeric>

#ifdef APPKIT_TEST
extern std::optional<bool> scanTestReduceMotion;
#endif

namespace {
bool reduceScanMotion() {
#ifdef APPKIT_TEST
    if (scanTestReduceMotion) {
        return *scanTestReduceMotion;
    }
#endif
    return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

constexpr CGFloat toolbarButtonSize = 24;
constexpr CGFloat toolbarGap = 3;
constexpr CGFloat toolbarOuterInset = 3;
constexpr CGFloat singleTabWidth = 88;
constexpr CGFloat tabWidth = 130;
constexpr CGFloat tabSideInset = 1.5;
constexpr CGFloat contentInset = 9;
constexpr CGFloat iconGap = 4;
constexpr CGFloat closeInset = 6;
constexpr CGFloat dragThreshold = 4;
constexpr CGFloat dragEdge = 12;
constexpr CGFloat dragVerticalTolerance = 8;
constexpr NSTimeInterval dragPageInterval = 0.24;
constexpr NSTimeInterval pageDuration = 0.17;
constexpr NSTimeInterval repeatDelay = 0.4;
constexpr NSTimeInterval repeatInterval = 0.2;
constexpr NSInteger middleButton = 2;
constexpr CGFloat glyphStroke = 1.75;
constexpr CGFloat slashInset = 2;
constexpr CGFloat offlineImageOpacity = 0.65;
constexpr CGFloat offlineTextOpacity = 0.7;
constexpr CGFloat idleTabBlend = 1.0 / 3;
constexpr CGFloat tabPageInset = 4;
constexpr CGFloat buttonSize = 18;
constexpr CGFloat tabHeight = 27;
constexpr CGFloat tabFoot = 4;
constexpr CGFloat railInset = 11;
constexpr CGFloat railHeight = 2;
constexpr CGFloat railBottomGap = 2;
constexpr NSTimeInterval frameInterval = 1. / 60;
constexpr CGFloat toolbarHeight = toolbarOuterInset + tabHeight + tabPageInset;

NSRect scanRail(NSRect tab) {
    return NSMakeRect(NSMinX(tab) + railInset, NSMaxY(tab) - railBottomGap - railHeight,
        NSWidth(tab) - 2 * railInset, railHeight);
}
} // namespace

static NSImage *offlineIcon(NSString *name) {
    static NSMutableDictionary<NSString *, NSImage *> *icons = [NSMutableDictionary dictionary];
    if (!icons[name]) {
        NSImage *image = [NSImage imageWithSize:NSMakeSize(appkit::iconSize, appkit::iconSize)
                                        flipped:NO
                                 drawingHandler:^BOOL(NSRect rect) {
                                     [ThemeIcon(name) drawInRect:rect
                                                        fromRect:NSZeroRect
                                                       operation:NSCompositingOperationSourceOver
                                                        fraction:offlineImageOpacity];
                                     NSBezierPath *slash = [NSBezierPath bezierPath];
                                     [slash moveToPoint:NSMakePoint(slashInset, appkit::iconSize - slashInset)];
                                     [slash lineToPoint:NSMakePoint(appkit::iconSize - slashInset, slashInset)];
                                     slash.lineCapStyle = NSLineCapStyleRound;
                                     slash.lineWidth = 2 * glyphStroke;
                                     [ThemeColor(@"tabStrip") setStroke];
                                     [slash stroke];
                                     slash.lineWidth = glyphStroke;
                                     [NSColor.systemRedColor setStroke];
                                     [slash stroke];
                                     return YES;
                                 }];
        image.accessibilityDescription = @"Offline";
        icons[name] = image;
    }
    return icons[name];
}

enum class ButtonSymbol { Add, Previous, Next, Close };

@interface RoundButton : NSButton
@property(nonatomic) ButtonSymbol symbol;
@end
@implementation RoundButton
- (instancetype)initWithSymbol:(ButtonSymbol)symbol
                         label:(NSString *)label
                        target:(id)owner
                        action:(SEL)action {
    self = [super initWithFrame:NSMakeRect(0, 0, buttonSize, buttonSize)];
    if (self) {
        self.symbol = symbol;
        self.target = owner;
        self.action = action;
        self.title = @"";
        self.bordered = NO;
        self.toolTip = label;
        [self setAccessibilityLabel:label];
        [self addTrackingArea:[[NSTrackingArea alloc]
                                  initWithRect:self.bounds
                                       options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp |
                                               NSTrackingInVisibleRect
                                         owner:self
                                      userInfo:nil]];
    }
    return self;
}
- (void)mouseEntered:(NSEvent *)event {
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent *)event {
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
    NSPoint mouse = [self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
    CGFloat cx = floor(NSMidX(self.bounds)), cy = floor(NSMidY(self.bounds));
    if (self.enabled && (self.highlighted || (NSApp.active && NSPointInRect(mouse, self.bounds)))) {
        [ThemeColor(self.highlighted ? @"controlPressed" : @"controlHover") setFill];
        NSRect circle = NSMakeRect(cx - buttonSize / 2, cy - buttonSize / 2, buttonSize, buttonSize);
        [[NSBezierPath bezierPathWithOvalInRect:circle] fill];
    }
    [ThemeColor(self.enabled ? @"foreground" : @"mutedForeground") set];
    NSBezierPath *path = [NSBezierPath bezierPath];
    constexpr CGFloat center = buttonSize / 2;
    if (self.symbol == ButtonSymbol::Add) {
        constexpr CGFloat arm = 5;
        constexpr CGFloat stroke = 2;
        NSRectFill(NSMakeRect(cx - arm, cy - stroke / 2, 2 * arm, stroke));
        NSRectFill(NSMakeRect(cx - stroke / 2, cy - arm, stroke, 2 * arm));
    } else if (self.symbol == ButtonSymbol::Close) {
        path.lineWidth = glyphStroke;
        path.lineCapStyle = NSLineCapStyleRound;
        constexpr CGFloat arm = 3;
        constexpr CGFloat low = center - arm, high = center + arm;
        [path moveToPoint:NSMakePoint(low, low)];
        [path lineToPoint:NSMakePoint(high, high)];
        [path moveToPoint:NSMakePoint(low, high)];
        [path lineToPoint:NSMakePoint(high, low)];
        [path stroke];
    } else {
        constexpr CGFloat arrowRadius = 5, backOffset = 2;
        CGFloat direction = self.symbol == ButtonSymbol::Next ? 1 : -1;
        CGFloat back = center - direction * backOffset;
        [path moveToPoint:NSMakePoint(back, center - arrowRadius)];
        [path lineToPoint:NSMakePoint(back + direction * arrowRadius, center)];
        [path lineToPoint:NSMakePoint(back, center + arrowRadius)];
        [path fill];
    }
}
@end

NSButton *MakeAddButton(NSString *label, id target, SEL action) {
    return [[RoundButton alloc] initWithSymbol:ButtonSymbol::Add label:label target:target action:action];
}

@interface TabScan : NSObject
@property(nonatomic) double offset;
@property(nonatomic, strong) NSNumber *count;
@end
@implementation TabScan
@end

@interface LibraryBar ()
- (void)pageDuringDrag:(NSPoint)location;
- (NSNumber *)scanCountForLibrary:(NSString *)identifier;
- (void)drawScanForTab:(NSInteger)index inRect:(NSRect)rect;
@end

/* retain AppKit's keyboard navigation and accessibility. */
@interface LibraryTabs : NSSegmentedControl <NSViewToolTipOwner>
@property(nonatomic, weak) LibraryBar *bar;
@property(nonatomic, copy) NSArray<NSString *> *identifiers;
@property(nonatomic, copy) NSArray<NSString *> *hints;
- (NSInteger)tabAtPoint:(NSPoint)point;
- (NSRect)tabRect:(NSInteger)index;
@end
@implementation LibraryTabs {
    CGFloat dropX;
}
- (NSRect)tabRect:(NSInteger)index {
    CGFloat width = self.segmentCount == 1 ? singleTabWidth : tabWidth;
    return NSMakeRect(tabFoot + index * width, 0, width, tabHeight);
}
- (NSEdgeInsets)alignmentRectInsets {
    return NSEdgeInsetsZero;
}
- (void)setSelectedSegment:(NSInteger)index {
    [super setSelectedSegment:index];
    self.needsDisplay = YES;
}
- (NSInteger)tabAtPoint:(NSPoint)point {
    for (NSInteger i = 0; i < self.segmentCount; ++i) {
        if (NSPointInRect(point, [self tabRect:i])) {
            return i;
        }
    }
    return -1;
}
- (NSString *)toolTipForSegment:(NSInteger)index {
    NSNumber *updates = [self.bar scanCountForLibrary:self.identifiers[index]];
    if (!updates) {
        return self.hints[index];
    }
    NSString *label = [self labelForSegment:index];
    NSString *count = [NSNumberFormatter localizedStringFromNumber:updates
                                                       numberStyle:NSNumberFormatterDecimalStyle];
    return [NSString stringWithFormat:@"Indexing %@\nTracks processed: %@", label, count];
}
- (NSString *)view:(NSView *)view
    stringForToolTip:(NSToolTipTag)tag
               point:(NSPoint)point
            userData:(void *)data
{
    NSInteger index = [self tabAtPoint:point];
    return index < 0 ? nil : [self toolTipForSegment:index];
}
- (NSMenu *)menuForEvent:(NSEvent *)event {
    NSInteger index = [self tabAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    if (!self.enabled || index < 0) {
        return nil;
    }
    return [(Browser *)self.target menuForLibraryTab:[self tagForSegment:index]];
}
- (void)rightMouseDown:(NSEvent *)event {
    NSMenu *menu = [self menuForEvent:event];
    if (menu) {
        [NSMenu popUpContextMenu:menu withEvent:event forView:self];
    }
}
- (void)mouseDown:(NSEvent *)event {
    if (event.modifierFlags & NSEventModifierFlagControl) {
        [self rightMouseDown:event];
        return;
    }
    NSPoint start = [self convertPoint:event.locationInWindow fromView:nil];
    NSInteger source = [self tabAtPoint:start];
    if (!self.enabled || source < 0) {
        return;
    }

    /* wait for release before selecting. dragging an offline tab must not retry it. */
    BOOL dragging = NO;
    NSInteger destination = -1;
    NSPoint location = event.locationInWindow;
    while (self.window) {
        NSEvent *next =
            [self.window nextEventMatchingMask:NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp |
                                               (dragging ? NSEventMaskPeriodic : 0)];
        if (!next || !self.window) {
            destination = -1;
            break;
        }
        if (next.type == NSEventTypePeriodic) {
            [self.bar pageDuringDrag:location];
        } else {
            location = next.locationInWindow;
        }
        NSPoint point = [self convertPoint:location fromView:nil];
        if (!dragging && std::hypot(point.x - start.x, point.y - start.y) >= dragThreshold) {
            dragging = YES;
            [NSCursor.closedHandCursor push];
            [NSEvent startPeriodicEventsAfterDelay:dragPageInterval withPeriod:dragPageInterval];
        }
        if (dragging) {
            /* a held drag at either edge scrolls by one tab without selecting it. */
            NSRect visible = self.visibleRect;
            if (NSPointInRect(point, NSInsetRect(visible, -dragEdge, -dragVerticalTolerance))) {
                point.x = std::clamp(point.x, NSMinX(visible) + tabFoot, NSMaxX(visible) - tabFoot - 1);
                point.y = NSMidY(visible);
            } else {
                point.y = -1;
            }
        }
        destination = [self tabAtPoint:point];
        if (next.type == NSEventTypeLeftMouseUp) {
            break;
        }
        dropX = 0;
        if (dragging && destination >= 0 && source != destination) {
            NSRect rect = [self tabRect:destination];
            dropX = destination < source ? NSMinX(rect) : NSMaxX(rect);
        }
        self.needsDisplay = YES;
        [self displayIfNeeded];
    }

    if (dragging) {
        [NSEvent stopPeriodicEvents];
        [NSCursor pop];
        dropX = 0;
        self.needsDisplay = YES;
        if (destination >= 0 && source != destination && self.window) {
            NSMutableArray *order = [self.identifiers mutableCopy];
            [order removeObjectAtIndex:source];
            [order insertObject:self.identifiers[source] atIndex:destination];
            auto draft = appkit::SavedLibraries();
            /* a temporary fallback has no saved slot to move. */
            for (NSString *key in self.identifiers) {
                if (!draft.IsOpen(key.intValue)) {
                    [order removeObject:key];
                }
            }
            /* keep entries only visible in other clients in their original slots. */
            NSUInteger next = 0;
            for (auto &identity : draft.order) {
                NSString *key = identity ? @(identity).stringValue : appkit::defaultLocalTabID;
                if ([order containsObject:key]) {
                    identity = [order[next++] intValue];
                }
            }
            [(Browser *)self.target report:appkit::SaveLibraries(draft)];
            [(Browser *)self.target syncTabs];
        }
    } else if (source == destination && self.window) {
        self.selectedSegment = source;
        [self sendAction:self.action to:self.target];
    }
}
- (void)mouseEntered:(NSEvent *)event {
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent *)event {
    self.needsDisplay = YES;
}
- (void)drawTab:(NSInteger)index {
    BOOL selected = index == self.selectedSegment;
    NSRect tab = [self tabRect:index];
    NSPoint mouse = [self convertPoint:self.window.mouseLocationOutsideOfEventStream fromView:nil];
    BOOL hot = NSApp.active && self.enabled && NSPointInRect(mouse, tab);
    constexpr CGFloat radius = 10;
    CGFloat left = NSMinX(tab) + tabSideInset;
    CGFloat right = NSMaxX(tab) - tabSideInset;
    /* mirror the outline toward the library without flipping the text or icons. */
    CGFloat inset = selected ? 0.5 : 1;
    CGFloat cap = _bar.dockedAtBottom ? NSMaxY(tab) - 0.5 : NSMinY(tab) + 0.5;
    CGFloat base = _bar.dockedAtBottom ? NSMinY(tab) + inset : NSMaxY(tab) - inset;
    NSBezierPath *path = [NSBezierPath bezierPath];
    [path moveToPoint:NSMakePoint(left - tabFoot, base)];
    [path appendBezierPathWithArcFromPoint:NSMakePoint(left, base)
                                   toPoint:NSMakePoint(left, cap)
                                    radius:tabFoot];
    [path appendBezierPathWithArcFromPoint:NSMakePoint(left, cap)
                                   toPoint:NSMakePoint(right, cap)
                                    radius:radius];
    [path appendBezierPathWithArcFromPoint:NSMakePoint(right, cap)
                                   toPoint:NSMakePoint(right, base)
                                    radius:radius];
    [path appendBezierPathWithArcFromPoint:NSMakePoint(right, base)
                                   toPoint:NSMakePoint(right + tabFoot, base)
                                    radius:tabFoot];
    NSColor *fill = ThemeColor(selected ? @"tabSurface" : @"tabHover");
    if (!selected && !hot) {
        fill = [ThemeColor(@"tabStrip") blendedColorWithFraction:idleTabBlend
                                                         ofColor:ThemeColor(@"tabSurface")];
    }
    [fill setFill];
    [path fill];
    if (selected) {
        /* clear the divider under both flares before stroking the open outline. */
        NSRectFill(NSMakeRect(left - tabFoot, base - 0.5, right - left + 2 * tabFoot, 1));
        [ThemeColor(@"tabOutline") setStroke];
        [path stroke];
    }

    NSString *label = [self labelForSegment:index];
    NSMutableParagraphStyle *paragraph = [NSMutableParagraphStyle new];
    paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
    NSImage *icon = [self imageForSegment:index];
    NSColor *text = ThemeColor(@"foreground");
    if (icon == offlineIcon(@"network-live") || icon == offlineIcon(@"network-server")) {
        text = [text colorWithAlphaComponent:offlineTextOpacity];
    }
    NSDictionary *style = @{
        NSFontAttributeName : self.font,
        NSForegroundColorAttributeName : text,
        NSParagraphStyleAttributeName : paragraph
    };
    NSSize size = [label sizeWithAttributes:style];
    CGFloat step = icon.size.width + iconGap;
    NSRect content = NSInsetRect(tab, contentInset, 0);
    if ([self tagForSegment:index]) {
        content.size.width -= buttonSize;
    }
    CGFloat width = std::min(size.width, NSWidth(content) - step);
    CGFloat x = floor(NSMidX(content) - (step + width) / 2);
    NSRect imageRect =
        NSMakeRect(x, floor(NSMidY(tab) - icon.size.height / 2), icon.size.width, icon.size.height);
    [icon drawInRect:imageRect
              fromRect:NSZeroRect
             operation:NSCompositingOperationSourceOver
              fraction:1
        respectFlipped:YES
                 hints:nil];
    [label drawInRect:NSMakeRect(x + step, floor(NSMidY(tab) - size.height / 2), ceil(width), ceil(size.height))
        withAttributes:style];
    [self.bar drawScanForTab:index inRect:tab];
}
- (void)drawRect:(NSRect)dirty {
    /* the selected tab's flared corners overlap its neighbor. */
    for (NSInteger index = 0; index < self.segmentCount; ++index) {
        if (index != self.selectedSegment && [self needsToDrawRect:NSInsetRect([self tabRect:index], -tabFoot, 0)]) {
            [self drawTab:index];
        }
    }
    if (self.selectedSegment >= 0 &&
        [self needsToDrawRect:NSInsetRect([self tabRect:self.selectedSegment], -tabFoot, 0)])
    {
        [self drawTab:self.selectedSegment];
    }
    if (dropX) {
        [ThemeColor(@"accent") setFill];
        constexpr CGFloat markerInset = 3, markerWidth = 2;
        NSRectFill(NSMakeRect(dropX - markerWidth / 2, markerInset, markerWidth,
                              NSHeight(self.bounds) - 2 * markerInset));
    }
}
@end

@implementation LibraryBar {
    __weak Browser *target;
    NSView *strip, *viewport, *dragHandle;
    NSButton *add, *previous, *next;
    __weak NSButton *middlePressed;
    NSInteger first, capacity;
    CGFloat scrollDistance;
    NSString *selection;
    LibraryTabs *tabs;
    NSMutableDictionary<NSString *, TabScan *> *scans;
    NSTimer *scanTimer;
    double cycleStart;
}

- (instancetype)initWithTarget:(Browser *)browser buttons:(NSArray<NSButton *> *)buttons {
    self = [super initWithFrame:NSZeroRect];
    if (!self) {
        return nil;
    }
    target = browser;
    scans = [NSMutableDictionary dictionary];
    [NSWorkspace.sharedWorkspace.notificationCenter addObserver:self
        selector:@selector(scanDisplayChanged:)
        name:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification
        object:nil];
    strip = [NSView new];
    [strip.heightAnchor constraintEqualToConstant:tabHeight].active = YES;
    viewport = [NSView new];
    viewport.wantsLayer = YES;
    viewport.layer.masksToBounds = YES;
    viewport.clipsToBounds = YES;
    [strip addSubview:viewport];

    add = MakeAddButton(@"Add library", browser, @selector(addLibrary:));
    previous = [[RoundButton alloc] initWithSymbol:ButtonSymbol::Previous
                                             label:@"Scroll tabs left"
                                            target:self
                                            action:@selector(page:)];
    next = [[RoundButton alloc] initWithSymbol:ButtonSymbol::Next
                                         label:@"Scroll tabs right"
                                        target:self
                                        action:@selector(page:)];
    for (NSButton *arrow in @[ previous, next ]) {
        arrow.continuous = YES;
        [arrow setPeriodicDelay:repeatDelay interval:repeatInterval];
    }
    add.identifier = @"addTab";
    previous.identifier = @"previousTabPage";
    next.identifier = @"nextTabPage";
    [strip addSubview:add];
    [strip addSubview:previous];
    [strip addSubview:next];
    self.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    self.alignment = NSLayoutAttributeTop;
    self.detachesHiddenViews = NO;
    self.spacing = toolbarGap;
    self.dockedAtBottom = NO;
    [self.heightAnchor constraintEqualToConstant:toolbarHeight].active = YES;
    [self addArrangedSubview:strip];
    for (NSButton *button in buttons) {
        [self addArrangedSubview:button];
        [button.widthAnchor constraintEqualToConstant:toolbarButtonSize].active = YES;
        [button.heightAnchor constraintEqualToConstant:toolbarButtonSize].active = YES;
    }
    std::vector<LibraryTab> initial{{appkit::defaultLocalTabID, @"Local"}};
    [self displayTabs:initial selected:0];
    return self;
}

- (void)dealloc {
    [scanTimer invalidate];
}

- (void)viewDidMoveToWindow {
    [super viewDidMoveToWindow];
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
    [center removeObserver:self name:NSWindowDidChangeOcclusionStateNotification object:nil];
    if (self.window) {
        [center addObserver:self selector:@selector(scanDisplayChanged:)
            name:NSWindowDidChangeOcclusionStateNotification object:self.window];
    }
    [self updateScanAnimation];
}

- (void)scanDisplayChanged:(NSNotification *)notification {
    [self updateScanAnimation];
}

- (void)updateScanAnimation {
    BOOL visible = NO;
    for (NSInteger i = first; i < first + capacity && i < tabs.segmentCount; ++i) {
        TabScan *scan = scans[tabs.identifiers[i]];
        if (scan) {
            [tabs setNeedsDisplayInRect:scanRail([tabs tabRect:i])];
            visible |= scan.count != nil;
        }
    }
    if (!visible || !(self.window.occlusionState & NSWindowOcclusionStateVisible) || reduceScanMotion()) {
        [scanTimer invalidate];
        scanTimer = nil;
    }
    else if (!scanTimer) {
        __weak LibraryBar *bar = self;
        scanTimer = [NSTimer timerWithTimeInterval:frameInterval repeats:YES block:^(NSTimer *) {
            [bar updateScanAnimation];
        }];
        [NSRunLoop.mainRunLoop addTimer:scanTimer forMode:NSRunLoopCommonModes];
    }
}

- (NSNumber *)scanCountForLibrary:(NSString *)identifier {
    return scans[identifier].count;
}

- (void)setScanCount:(NSNumber *)count forLibrary:(NSString *)identifier {
    NSInteger index = [tabs.identifiers indexOfObject:identifier];
    if (index == NSNotFound) {
        return;
    }
    TabScan *scan = scans[identifier];
    if (!scan) {
        if (!count) {
            return;
        }
        std::vector<double> offsets;
        for (TabScan *other in scans.allValues) {
            if (other.count) {
                offsets.push_back(other.offset);
            }
        }
        scan = [TabScan new];
        scan.offset = appkit::ScanOffset(std::move(offsets), arc4random() / (UINT32_MAX + 1.));
        scans[identifier] = scan;
    }
    scan.count = count;
    if (!count && (index < first || index >= first + capacity)) {
        /* the clipped document can still have the last frame in its backing layer. */
        [tabs setNeedsDisplayInRect:scanRail([tabs tabRect:index])];
        [scans removeObjectForKey:identifier];
    }
    [self updateScanAnimation];
}

- (void)drawScanForTab:(NSInteger)index inRect:(NSRect)rect {
    NSString *identifier = tabs.identifiers[index];
    TabScan *scan = scans[identifier];
    NSRect rail = scanRail(rect);
    if (!scan || ![tabs needsToDrawRect:rail]) {
        return;
    }
    if (!scan.count) {
        /* a second stage can start before AppKit paints the first stage's removal. */
        [scans removeObjectForKey:identifier];
        return;
    }
    const double phase = (CACurrentMediaTime() - cycleStart) / appkit::ScanPeriod(NSWidth(rail));
    auto stroke = appkit::ScanSegment(phase + scan.offset, reduceScanMotion());
    auto fill = [&](double left, double right) {
        CGFloat width = (right - left) * NSWidth(rail);
        if (width > 0) {
            NSRect piece = NSMakeRect(NSMinX(rail) + left * NSWidth(rail), NSMinY(rail), width, railHeight);
            [[NSBezierPath bezierPathWithRoundedRect:piece xRadius:railHeight / 2 yRadius:railHeight / 2] fill];
        }
    };
    NSColor *accent = ThemeColor(@"accent");
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:rail xRadius:railHeight / 2 yRadius:railHeight / 2];
    [[accent colorWithAlphaComponent:0.16] setFill];
    [path fill];
    [NSGraphicsContext saveGraphicsState];
    [path addClip];
    [accent setFill];
    if (stroke.head < stroke.tail) {
        fill(stroke.tail, 1);
        fill(0, stroke.head);
    }
    else {
        fill(stroke.tail, stroke.head);
    }
    [NSGraphicsContext restoreGraphicsState];
}

- (void)installDragHandle:(NSView *)handle {
    [dragHandle removeFromSuperview];
    dragHandle = handle;
    [strip addSubview:handle];
    self.needsLayout = YES;
}
- (void)setDockedAtBottom:(BOOL)bottom {
    _dockedAtBottom = bottom;
    self.edgeInsets = bottom ? NSEdgeInsetsMake(tabPageInset, 0, toolbarOuterInset, tabFoot)
                             : NSEdgeInsetsMake(toolbarOuterInset, 0, tabPageInset, tabFoot);
    self.needsDisplay = YES;
    tabs.needsDisplay = YES;
}
- (void)positionTabs:(BOOL)animated {
    first = std::clamp<NSInteger>(first, 0, tabs.segmentCount - capacity);
    [self updateScanAnimation];
    previous.enabled = first > 0;
    next.enabled = first + capacity < tabs.segmentCount;
    NSPoint origin = NSMakePoint(-first * NSWidth([tabs tabRect:0]), 0);
    NSView *document = tabs.superview;
    if (NSEqualPoints(document.frame.origin, origin)) {
        return;
    }
    if (animated && AnimateWindow(self.window)) {
        [NSAnimationContext runAnimationGroup:^(NSAnimationContext *context) {
            context.duration = pageDuration;
            context.timingFunction = [CAMediaTimingFunction functionWithControlPoints:1.f / 3:0:2.f / 3:1];
            [[document animator] setFrameOrigin:origin];
        }];
    } else {
        [document setFrameOrigin:origin];
    }
}
- (void)layout {
    [super layout];
    /* reserve space for the controls before counting whole tabs. */
    constexpr CGFloat gap = 3;
    CGFloat width = NSWidth([tabs tabRect:0]);
    CGFloat available = NSWidth(strip.bounds) - 2 * tabFoot - gap - buttonSize;
    BOOL overflow = tabs.segmentCount * width > available;
    BOOL selectedVisible = tabs.selectedSegment >= first && tabs.selectedSegment < first + capacity;
    capacity =
        overflow ? std::max<NSInteger>(1, floor((available - 2 * buttonSize) / width)) : tabs.segmentCount;
    viewport.frame = NSMakeRect(0, 0, capacity * width + 2 * tabFoot, tabHeight);
    CGFloat x = NSMaxX(viewport.frame) + gap;
    CGFloat y = floor((tabHeight - buttonSize) / 2);
    [add setFrameOrigin:NSMakePoint(x, y)];
    [previous setFrameOrigin:NSMakePoint(x + buttonSize, y)];
    [next setFrameOrigin:NSMakePoint(x + 2 * buttonSize, y)];
    previous.hidden = next.hidden = !overflow;
    CGFloat start = NSMaxX(overflow ? next.frame : add.frame);
    dragHandle.frame = NSMakeRect(start, 0, std::max(0., NSWidth(strip.bounds) - start), tabHeight);
    if (selectedVisible) {
        first = std::max(first, tabs.selectedSegment - capacity + 1);
    }
    [self positionTabs:NO];
}
- (void)page:(NSButton *)sender {
    first += sender == next ? 1 : -1;
    [self positionTabs:YES];
}
- (void)scrollWheel:(NSEvent *)event {
    if (previous.hidden || !event.scrollingDeltaX) {
        [super scrollWheel:event];
        return;
    }
    if (event.phase == NSEventPhaseBegan) {
        scrollDistance = 0;
    }
    /* keep horizontal trackpad scrolling aligned to the same steps as the arrows. */
    scrollDistance += event.scrollingDeltaX;
    if (!event.hasPreciseScrollingDeltas || std::abs(scrollDistance) >= NSWidth([tabs tabRect:0]) / 2) {
        [self page:scrollDistance > 0 ? previous : next];
        scrollDistance = 0;
    }
}
- (void)pageDuringDrag:(NSPoint)location {
    NSPoint point = [viewport convertPoint:location fromView:nil];
    if (NSPointInRect(point, NSInsetRect(viewport.bounds, -dragEdge, -dragVerticalTolerance))) {
        first += point.x < dragEdge ? -1 : point.x > NSWidth(viewport.bounds) - dragEdge ? 1 : 0;
        [self positionTabs:NO];
    }
}
- (NSButton *)closeButtonAtEvent:(NSEvent *)event {
    NSPoint point = [tabs convertPoint:event.locationInWindow fromView:nil];
    NSInteger index = [tabs tabAtPoint:point];
    if (index < 0 || !NSPointInRect(point, tabs.visibleRect)) {
        return nil;
    }
    NSInteger tag = [tabs tagForSegment:index];
    return tag ? (NSButton *)[tabs.superview viewWithTag:tag] : nil;
}
- (void)otherMouseDown:(NSEvent *)event {
    if (event.buttonNumber == middleButton) {
        middlePressed = [self closeButtonAtEvent:event];
    } else {
        [super otherMouseDown:event];
    }
}
- (void)otherMouseUp:(NSEvent *)event {
    if (event.buttonNumber == middleButton) {
        NSButton *close = middlePressed;
        middlePressed = nil;
        if (close && close == [self closeButtonAtEvent:event]) {
            [close performClick:nil];
        }
    } else {
        [super otherMouseUp:event];
    }
}
- (void)displayTabs:(const std::vector<LibraryTab> &)items selected:(NSInteger)selected {
    /* tags refer to the browser's original positions. new tabs follow the saved order. */
    const auto &order = appkit::SavedLibraries().order;
    std::vector<NSInteger> indices(items.size());
    std::iota(indices.begin(), indices.end(), 0);
    if (selected && !appkit::SavedLibraries().IsOpen(musik::cube::DefaultLocalLibrary)) {
        indices.erase(indices.begin());
    }
    std::stable_sort(indices.begin(), indices.end(), [&](NSInteger a, NSInteger b) {
        return std::find(order.begin(), order.end(), items[a].identifier.intValue) <
            std::find(order.begin(), order.end(), items[b].identifier.intValue);
    });
    NSMutableArray *labels = [NSMutableArray array];
    NSMutableArray *identifiers = [NSMutableArray array];
    for (NSInteger index : indices) {
        [labels addObject:items[index].title];
        [identifiers addObject:items[index].identifier];
    }

    /* put the close buttons beside the segmented control in the view hierarchy.
    AppKit can then dispatch a close click without first selecting the tab. */
    /* a background tab may disappear while the user is paging away from the active library. */
    BOOL rebuild = ![tabs.identifiers isEqualToArray:identifiers];
    BOOL reveal = ![selection isEqual:items[selected].identifier] ||
                  (rebuild && tabs.selectedSegment >= first && tabs.selectedSegment < first + capacity);
    for (NSInteger i = 0; !rebuild && i < tabs.segmentCount; ++i) {
        rebuild = [tabs tagForSegment:i] != indices[i];
    }
    if (rebuild) {
        const auto now = CACurrentMediaTime();
        /* changing between one and many tabs changes the rail width and period. */
        double phase = tabs
            ? std::fmod((now - cycleStart) / appkit::ScanPeriod(NSWidth(scanRail([tabs tabRect:0]))), 1.)
            : 0;
        [tabs.superview removeFromSuperview];
        tabs = [LibraryTabs segmentedControlWithLabels:labels
                                          trackingMode:NSSegmentSwitchTrackingSelectOne
                                                target:target
                                                action:@selector(chooseLibrary:)];
        tabs.bar = self;
        tabs.identifier = @"libraryTabs";
        tabs.identifiers = identifiers;
        cycleStart = now - phase * appkit::ScanPeriod(NSWidth(scanRail([tabs tabRect:0])));
        for (NSString *key in scans.allKeys) {
            if (![identifiers containsObject:key]) {
                [scans removeObjectForKey:key];
            }
        }
        tabs.segmentStyle = NSSegmentStyleSmallSquare;
        tabs.segmentDistribution = NSSegmentDistributionFillEqually;
        CGFloat width = NSMaxX([tabs tabRect:tabs.segmentCount - 1]) + tabFoot;
        tabs.frame = NSMakeRect(0, 0, width, tabHeight);
        NSView *document = [[NSView alloc] initWithFrame:tabs.frame];
        [document addSubview:tabs];
        for (NSInteger i = 0; i < tabs.segmentCount; ++i) {
            NSRect rect = [tabs tabRect:i];
            [tabs addTrackingArea:[[NSTrackingArea alloc]
                                      initWithRect:rect
                                           options:NSTrackingMouseEnteredAndExited | NSTrackingActiveInActiveApp
                                             owner:tabs
                                          userInfo:nil]];
            [tabs setTag:indices[i] forSegment:i];
            if (indices[i]) {
                NSButton *close =
                    [[RoundButton alloc] initWithSymbol:ButtonSymbol::Close
                                                  label:[@"Close " stringByAppendingString:labels[i]]
                                                 target:target
                                                 action:@selector(closeLibraryTab:)];
                close.tag = indices[i];
                close.frame = NSMakeRect(NSMaxX(rect) - buttonSize - closeInset,
                                         ceil((tabHeight - buttonSize) / 2), buttonSize, buttonSize);
                [document addSubview:close];
                rect.size.width = NSMinX(close.frame) - NSMinX(rect);
            }
            /* track the drawn tab once. resetting the tooltip on every batch can interrupt the hover delay. */
            [tabs addToolTipRect:rect owner:tabs userData:nullptr];
        }
        [viewport addSubview:document];
        self.needsLayout = YES;
    }
    NSMutableArray *hints = [NSMutableArray array];
    for (NSInteger i = 0; i < tabs.segmentCount; ++i) {
        if (![[tabs labelForSegment:i] isEqual:labels[i]]) {
            [tabs setLabel:labels[i] forSegment:i];
            NSButton *close = indices[i] ? (NSButton *)[tabs.superview viewWithTag:indices[i]] : nil;
            close.toolTip = [@"Close " stringByAppendingString:labels[i]];
            [close setAccessibilityLabel:close.toolTip];
        }
        const auto &item = items[indices[i]];
        NSString *reason = item.offlineReason;
        NSString *name = nil;
        switch (item.kind) {
            case TabKind::Local:
            case TabKind::LocalDaemon:
                name = @"computer";
                break;
            case TabKind::RemoteStream:
                name = @"network-live";
                break;
            case TabKind::RemoteControl:
                name = @"network-server";
                break;
        }
        NSImage *icon = reason ? offlineIcon(name) : ThemeIcon(name);
        NSString *hint = labels[i];
        if (reason) {
            NSString *action = indices[i] ? @"Right-click to reconnect." : @"Click to reconnect.";
            hint = [NSString stringWithFormat:@"%@ — Offline. %@\n%@", labels[i], action, reason];
        }
        [tabs setImage:icon forSegment:i];
        [hints addObject:hint];
    }
    tabs.hints = hints;
    [tabs selectSegmentWithTag:selected];
    tabs.needsDisplay = YES;
    [self layoutSubtreeIfNeeded];
    if (reveal) {
        selection = items[selected].identifier;
        first = std::clamp(first, tabs.selectedSegment - capacity + 1, tabs.selectedSegment);
        [self positionTabs:NO];
    }
}
- (void)drawRect:(NSRect)dirty {
    /* keep the page edge under the tabs even when the strip shows the backdrop. */
    if (!AppKitLiquidGlass()) {
        [ThemeColor(@"tabStrip") setFill];
        NSRectFill(self.bounds);
    }
    [ThemeColor(@"tabSurface") setFill];
    CGFloat page = _dockedAtBottom ? NSHeight(self.bounds) - tabPageInset : 0;
    NSRectFill(NSMakeRect(0, page, NSWidth(self.bounds), tabPageInset));
    [ThemeColor(@"tabOutline") setFill];
    NSRectFill(NSMakeRect(0, _dockedAtBottom ? page - 1 : tabPageInset, NSWidth(self.bounds), 1));
}
@end
