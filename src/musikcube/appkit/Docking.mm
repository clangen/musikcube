#import "Browser.h"
#import <Carbon/Carbon.h>
#include "../shared/dock-tree.h"

namespace {
using docking::DockEdge;
using docking::ResizeAxis;

constexpr CGFloat titleInset = 6, headingHeight = 19;
constexpr CGFloat floatingMinWidth = 180, floatingMinHeight = 62;
constexpr CGFloat targetSize = 28, targetMargin = 8, targetGap = 3;
constexpr CGFloat dragThreshold = 4;
constexpr NSEventMask trackingMask = NSEventMaskLeftMouseDragged | NSEventMaskLeftMouseUp | NSEventMaskKeyDown;

/* ordinal values are stored in AppKitDockLayout. */
enum class Pane { Genres, Artists, Albums, Sources, Tracks, Equalizer, Count };
struct DockRect {
    int left, top, right, bottom;
};
struct DockPoint {
    int x, y;
};
struct DockSize {
    int cx, cy;
};
using Tree = docking::DockTree<Pane, Pane::Tracks, size_t(Pane::Count), DockRect, DockPoint, DockSize, 3>;

NSArray<NSString *> *paneKeys() {
    return @[ @"category0", @"category1", @"category2", @"sources", @"tracks", @"equalizer" ];
}
NSString *paneTitle(NSString *part) {
    if ([part isEqual:@"player"]) {
        return @"Playback";
    }
    if ([part isEqual:@"tabs"]) {
        return @"Library Tabs";
    }
    return @[ @"Genres", @"Artists", @"Albums", @"Sources", @"Tracks",
              @"Equalizer" ][[paneKeys() indexOfObject:part]];
}
DockPoint logicalPoint(NSPoint point) { return {int(floor(point.x)), int(floor(point.y))}; }
NSRect frame(DockRect rect) {
    return NSMakeRect(rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top);
}
bool cancelled(NSEvent *event) {
    return !event || (event.type == NSEventTypeKeyDown && event.keyCode == kVK_Escape);
}

class Layout : public Tree {
  public:
    void Arrange(DockRect bounds, const HiddenPanes &hidden) { Tree::Arrange(bounds, hidden, {90, 48}); }

    void Reset(bool right, NSArray<NSNumber *> *order) {
        auto category = [&](NSUInteger i) { return Leaf(Pane(order[i].unsignedIntegerValue)); };
        auto row = Split(true, RatioScale / 3, category(0), Split(true, EqualShare, category(1), category(2)));
        auto browser = Split(false, RatioScale * 22 / 100, std::move(row), Leaf(Pane::Tracks));
        constexpr int sidebar = RatioScale * 17 / 100;
        root = right ? Split(true, RatioScale - sidebar, std::move(browser), Leaf(Pane::Sources))
                     : Split(true, sidebar, Leaf(Pane::Sources), std::move(browser));
    }

    bool SourcesRight() const {
        return root->horizontal && !root->second->split && root->second->item == Pane::Sources;
    }

    bool Restore(NSString *value) {
        if (!value.length || value.length > 128 || ![value canBeConvertedToEncoding:NSASCIIStringEncoding]) {
            return false;
        }
        std::string text(value.UTF8String);
        if (!Deserialize(std::wstring(text.begin(), text.end()))) {
            return false;
        }
        for (size_t i = 0; i < size_t(Pane::Count); ++i) {
            if (Pane(i) != Pane::Equalizer && !Contains(Pane(i))) {
                return false;
            }
        }
        return true;
    }

    void Save() const {
        auto text = Serialize();
        appkit::SetPreference(@"DockLayout", Text(std::string(text.begin(), text.end())));
    }
};
} // namespace

/* keep the heading reachable even when the bands need to scroll. */
@interface EqualizerPane : NSView
@property(nonatomic, strong) NSView *heading;
@property(nonatomic, strong) NSScrollView *scroll;
@property(nonatomic) NSSize minimum;
@end
@implementation EqualizerPane
- (void)layout {
    [super layout];
    CGFloat height = std::max(0., NSHeight(self.bounds) - headingHeight);
    _heading.frame = NSMakeRect(0, height, NSWidth(self.bounds), headingHeight);
    _scroll.frame = NSMakeRect(0, 0, NSWidth(self.bounds), height);
    NSView *controls = _scroll.documentView;
    controls.frame = NSMakeRect(0, 0, std::max(_minimum.width, _scroll.contentSize.width),
                                std::max(_minimum.height, _scroll.contentSize.height));
}
@end

@implementation DockView {
    Layout _tree;
    NSArray<NSView *> *_views;
}
- (BOOL)isFlipped {
    return YES;
}
- (CGFloat)dividerThickness {
    return Tree::SplitterGap;
}
- (BOOL)sourcesRight {
    return _tree.SourcesRight();
}
- (void)configureSources:(NSView *)sources
              categories:(NSArray<NSScrollView *> *)tables
                  tracks:(NSView *)tracks {
    self.autoresizesSubviews = NO;
    self.clipsToBounds = YES;
    _views = @[ tables[0], tables[1], tables[2], sources, tracks ];
    for (NSView *view in _views) {
        view.clipsToBounds = YES;
        [self addSubview:view];
    }
    auto prefs = appkit::Preferences();
    _showsCategories = YES;
    _showsGenres = ![prefs[@"HideGenres"] boolValue];
    if (!_tree.Restore(prefs[@"DockLayout"])) {
        NSArray *order = prefs[@"CategoryOrder"];
        if (order.count != appkit::categoryCount || ![order containsObject:@0] || ![order containsObject:@1] ||
            ![order containsObject:@2]) {
            order = @[ @0, @1, @2 ];
        }
        _tree.Reset([prefs[@"SourcesPosition"] boolValue], order);
    }
    self.needsLayout = YES;
}
- (void)setEqualizerPane:(EqualizerPane *)pane {
    if (pane) {
        pane.clipsToBounds = YES;
        _views = [_views arrayByAddingObject:pane];
        [self addSubview:pane];
        if (!_tree.Contains(Pane::Equalizer)) {
            _tree.Move(Pane::Equalizer, Pane::Tracks, DockEdge::Bottom,
                       {0, int(ceil(pane.minimum.height + headingHeight))});
        }
    } else {
        [_views.lastObject removeFromSuperview];
        _views = [_views subarrayWithRange:NSMakeRange(0, size_t(Pane::Equalizer))];
    }
    self.needsLayout = YES;
    [self.window layoutIfNeeded];
    _tree.Save();
}
- (NSView *)viewForPart:(NSString *)part {
    return _views[[paneKeys() indexOfObject:part]];
}
- (void)setShowsCategories:(BOOL)show {
    if (_showsCategories != show) {
        _showsCategories = show;
        self.needsLayout = YES;
    }
}
- (void)setShowsGenres:(BOOL)show {
    _showsGenres = show;
    appkit::SetPreference(@"HideGenres", @(!show));
    self.needsLayout = YES;
}
- (Tree::HiddenPanes)hiddenPanes {
    Tree::HiddenPanes hidden;
    hidden.set(size_t(Pane::Equalizer), _views.count == size_t(Pane::Equalizer));
    for (NSUInteger i = 0; i < _views.count; ++i) {
        hidden.set(i, _views[i].superview != self || (i < appkit::categoryCount && !_showsCategories) ||
                          (Pane(i) == Pane::Genres && !_showsGenres));
    }
    return hidden;
}
- (void)layout {
    [super layout];
    auto hidden = [self hiddenPanes];
    _tree.Arrange({0, 0, int(NSWidth(self.bounds)), int(NSHeight(self.bounds))}, hidden);
    for (NSUInteger i = 0; i < _views.count; ++i) {
        NSView *view = _views[i];
        if (view.superview == self) {
            view.hidden = hidden[i];
            if (!view.hidden) {
                view.frame = frame(_tree.Bounds(Pane(i)));
            }
        }
    }
    [self.window invalidateCursorRectsForView:self];
}
- (void)drawRect:(NSRect)dirty {
    [ThemeColor(@"background") setFill];
    NSRectFill(dirty);
}
- (void)resetCursorRects {
    for (NSView *view in _views) {
        if (view.superview != self || view.hidden) {
            continue;
        }
        NSRect r = view.frame;
        if (NSMaxX(r) < floor(NSWidth(self.bounds))) {
            [self addCursorRect:NSMakeRect(NSMaxX(r), NSMinY(r), self.dividerThickness, NSHeight(r))
                         cursor:NSCursor.resizeLeftRightCursor];
        }
        if (NSMaxY(r) < floor(NSHeight(self.bounds))) {
            [self addCursorRect:NSMakeRect(NSMinX(r), NSMaxY(r), NSWidth(r), self.dividerThickness)
                         cursor:NSCursor.resizeUpDownCursor];
        }
    }
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    return YES;
}
- (void)mouseDown:(NSEvent *)event {
    DockPoint start = logicalPoint([self convertPoint:event.locationInWindow fromView:nil]);
    if (_tree.ResizeDirectionAt(start) == ResizeAxis::None) {
        return;
    }
    const auto saved = _tree.Serialize();
    const auto bounds = _tree.RootBounds();
    const auto hidden = [self hiddenPanes];
    while (true) {
        NSEvent *next = [self.window nextEventMatchingMask:trackingMask];
        if (cancelled(next)) {
            _tree.Deserialize(saved);
            self.needsLayout = YES;
            return;
        }
        if (next.type == NSEventTypeKeyDown) {
            continue;
        }
        /* always measure from mouse-down so the divider can't get stuck at a limit. */
        auto point = logicalPoint([self convertPoint:next.locationInWindow fromView:nil]);
        _tree.Deserialize(saved);
        _tree.Arrange(bounds, hidden);
        _tree.ResizeAt(start, {point.x - start.x, point.y - start.y});
        self.needsLayout = YES;
        [self.window layoutIfNeeded];
        if (next.type == NSEventTypeLeftMouseUp) {
            _tree.Save();
            return;
        }
    }
}
- (void)reset {
    _tree.Reset(false, @[ @0, @1, @2 ]);
    self.showsGenres = YES;
    _tree.Save();
}
- (std::optional<Pane>)paneAt:(NSPoint)point {
    return _tree.Hit(logicalPoint(point));
}
- (NSRect)boundsForPane:(Pane)pane {
    return frame(_tree.Bounds(pane));
}
- (NSRect)movePane:(Pane)item beside:(std::optional<Pane>)target edge:(DockEdge)edge commit:(BOOL)commit {
    Layout next;
    next.Deserialize(_tree.Serialize());
    auto hidden = [self hiddenPanes];
    auto bounds = _tree.RootBounds();
    next.Arrange(bounds, hidden);
    NSSize size = _views[size_t(item)].frame.size;
    /* a full-height sidebar dropped above a list should leave room for the list. */
    NSRect area = frame(target ? _tree.Bounds(*target) : bounds);
    DockSize original{int(std::min(size.width, NSWidth(area) / 2)),
                      int(std::min(size.height, NSHeight(area) / 2))};
    if (target) {
        next.Move(item, *target, edge, original);
    } else {
        next.MoveToRoot(item, edge, original);
    }
    hidden.reset(size_t(item));
    next.Arrange(bounds, hidden);
    NSRect result = frame(next.Bounds(item));
    if (commit) {
        _tree = std::move(next);
        _tree.Save();
        self.needsLayout = YES;
    }
    return result;
}
@end

@interface DockGuide : NSView
@property(nonatomic, weak) DockView *dock;
@property(nonatomic, copy) NSString *part;
@property(nonatomic) NSRect barArea;
@property(nonatomic) CGFloat barHeight;
- (void)updateAt:(NSPoint)point;
- (std::optional<DockEdge>)commit;
@end

@implementation DockGuide {
    std::array<NSRect, 4> _outer, _inner;
    std::optional<Pane> _target;
    std::optional<DockEdge> _edge;
    NSRect _preview;
    NSPoint _pointer;
}
- (BOOL)isFlipped {
    return YES;
}
- (BOOL)isBar {
    return [_part isEqual:@"tabs"] || [_part isEqual:@"player"];
}
- (void)updateAt:(NSPoint)point {
    _pointer = point;
    _target.reset();
    _edge.reset();
    _preview = NSZeroRect;
    _inner = {};
    _outer = {};
    self.needsDisplay = YES;
    BOOL bar = [self isBar];
    if (!bar && _dock.hidden) {
        return;
    }
    NSRect area = self.bounds;
    CGFloat margin = targetMargin + targetSize / 2;
    auto square = [](CGFloat x, CGFloat y, CGFloat size) {
        return NSMakeRect(round(x - size / 2), round(y - size / 2), size, size);
    };
    if (!bar) {
        _outer[0] = square(margin, NSMidY(area), targetSize);
        _outer[1] = square(NSMaxX(area) - margin, NSMidY(area), targetSize);
    }
    _outer[2] = square(NSMidX(area), margin, targetSize);
    _outer[3] = square(NSMidX(area), NSMaxY(area) - margin, targetSize);
    auto hit = [&](const auto &buttons) {
        for (size_t i = 0; i < buttons.size(); ++i) {
            if (NSPointInRect(point, buttons[i])) {
                _edge = DockEdge(i);
                return;
            }
        }
    };
    hit(_outer);
    if (bar) {
        if (!_edge && NSPointInRect(point, area)) {
            if (point.y < margin * 2) {
                _edge = DockEdge::Top;
            } else if (point.y >= NSMaxY(area) - margin * 2) {
                _edge = DockEdge::Bottom;
            }
        }
        if (_edge) {
            _preview = _barArea;
            if (*_edge == DockEdge::Bottom) {
                _preview.origin.y = NSMaxY(_preview) - _barHeight;
            }
            _preview.size.height = _barHeight;
        }
        return;
    }
    Pane item = Pane([paneKeys() indexOfObject:_part]);
    if (!_edge) {
        NSPoint local = [_dock convertPoint:point fromView:self];
        _target = [_dock paneAt:local];
        if (!_target || *_target == item) {
            return;
        }
        NSRect pane = [_dock boundsForPane:*_target];
        NSRect r = [self convertRect:pane fromView:_dock];
        CGFloat size = std::min(targetSize, floor((std::min(NSWidth(r), NSHeight(r)) - 2 * targetGap) / 3));
        if (size >= 16) {
            CGFloat x = NSMidX(r), y = NSMidY(r), step = size + targetGap;
            _inner = {square(x - step, y, size), square(x + step, y, size), square(x, y - step, size),
                      square(x, y + step, size)};
            hit(_inner);
        }
        if (!_edge) {
            _edge = Tree::EdgeAt({int(NSMinX(pane)), int(NSMinY(pane)), int(NSMaxX(pane)), int(NSMaxY(pane))},
                                 logicalPoint(local));
        }
    }
    if (_edge) {
        NSRect r = [_dock movePane:item beside:_target edge:*_edge commit:NO];
        _preview = [self convertRect:r fromView:_dock];
    }
}
- (std::optional<DockEdge>)commit {
    if (_edge && ![self isBar]) {
        [_dock movePane:Pane([paneKeys() indexOfObject:_part]) beside:_target edge:*_edge commit:YES];
    }
    return _edge;
}
- (void)drawRect:(NSRect)dirty {
    NSColor *accent = NSColor.controlAccentColor;
    if (!NSIsEmptyRect(_preview)) {
        NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(_preview, 1, 1)
                                                             xRadius:6
                                                             yRadius:6];
        [[accent colorWithAlphaComponent:0.23] setFill];
        [path fill];
        [accent setStroke];
        path.lineWidth = 2;
        [path stroke];
    }
    auto badge = [&](NSRect r, NSString *label, BOOL selected) {
        NSBezierPath *box = [NSBezierPath bezierPathWithRoundedRect:r xRadius:6 yRadius:6];
        [(selected ? accent : ThemeColor(@"heading")) setFill];
        [box fill];
        [(selected ? NSColor.whiteColor : accent) setStroke];
        box.lineWidth = 1.5;
        [box stroke];
        NSDictionary *style = @{
            NSFontAttributeName : [NSFont boldSystemFontOfSize:12],
            NSForegroundColorAttributeName : selected ? NSColor.whiteColor : ThemeColor(@"headingText"),
        };
        NSSize size = [label sizeWithAttributes:style];
        [label drawAtPoint:NSMakePoint(round(NSMidX(r) - size.width / 2), round(NSMidY(r) - size.height / 2))
            withAttributes:style];
    };
    if (NSPointInRect(_pointer, self.bounds)) {
        NSString *title = paneTitle(_part);
        CGFloat width =
            ceil([title sizeWithAttributes:@{NSFontAttributeName : [NSFont boldSystemFontOfSize:12]}].width) +
            22;
        CGFloat x = _pointer.x + 16, y = _pointer.y + 18;
        if (x + width > NSWidth(self.bounds)) {
            x = _pointer.x - width - 16;
        }
        if (y + 25 > NSHeight(self.bounds)) {
            y = _pointer.y - 43;
        }
        badge(NSMakeRect(x, y, width, 25), title, NO);
    }
    for (size_t i = 0; i < 4; ++i) {
        NSString *label = @[ @"◀", @"▶", @"▲", @"▼" ][i];
        if (!NSIsEmptyRect(_outer[i])) {
            badge(_outer[i], label, !_target && _edge == DockEdge(i));
        }
        if (!NSIsEmptyRect(_inner[i])) {
            badge(_inner[i], label, _edge == DockEdge(i));
        }
    }
}
@end

@interface Browser (DockInput)
- (NSString *)headingForCategory:(NSTableView *)table filtered:(BOOL *)filtered;
- (BOOL)trackPane:(NSString *)part mouseDown:(NSEvent *)event;
- (void)floatPane:(NSString *)part at:(NSPoint)point;
- (void)returnPane:(NSString *)part;
@end

@interface DockPanel : NSPanel
@property(nonatomic, weak) Browser *app;
@property(nonatomic, copy) NSString *part;
@end
@implementation DockPanel
- (void)sendEvent:(NSEvent *)event {
    if (event.type == NSEventTypeLeftMouseDown && event.clickCount == 1 &&
        event.locationInWindow.y > NSMaxY(self.contentLayoutRect) &&
        event.locationInWindow.x > NSMaxX([self standardWindowButton:NSWindowZoomButton].frame) + 8) {
        [_app trackPane:_part mouseDown:event];
        return;
    }
    [super sendEvent:event];
}
@end

@interface LayoutHandle : NSTableHeaderView
@property(nonatomic, weak) Browser *app;
@property(nonatomic, copy) NSString *part;
@end
@implementation LayoutHandle
- (void)drawRect:(NSRect)dirty {
    if (!self.tableView && ![_part isEqual:@"equalizer"]) {
        return;
    }
    [(self.tableView ? ListHeaderColor(ListHeader::Category) : ThemeColor(@"heading")) setFill];
    NSRectFill(dirty);
    BOOL filtered = NO;
    NSString *title =
        self.tableView ? [_app headingForCategory:self.tableView filtered:&filtered] : paneTitle(_part);
    if (!title) {
        return;
    }
    NSMutableParagraphStyle *style = [NSMutableParagraphStyle new];
    style.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{
        NSParagraphStyleAttributeName : style,
        NSForegroundColorAttributeName : ThemeColor(filtered ? @"categoryFilterText" : @"headingText"),
        NSFontAttributeName : [NSFont boldSystemFontOfSize:appkit::secondaryFontSize]
    };
    CGFloat height = [title sizeWithAttributes:attrs].height;
    [title drawInRect:NSMakeRect(titleInset, (NSHeight(self.bounds) - height) / 2,
                                 NSWidth(self.bounds) - 2 * titleInset, height)
        withAttributes:attrs];
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event {
    return YES;
}
- (void)resetCursorRects {
    [self addCursorRect:self.bounds cursor:NSCursor.openHandCursor];
}
- (void)mouseDown:(NSEvent *)event {
    if (![_app trackPane:_part mouseDown:event] && self.tableView) {
        [self.window makeFirstResponder:self.tableView];
    }
}
@end

@implementation Browser (Docking)
- (NSString *)headingForCategory:(NSTableView *)table filtered:(BOOL *)filtered {
    NSUInteger i = [panes indexOfObjectIdenticalTo:table];
    if (i == NSNotFound) {
        return nil;
    }
    NSString *name = paneTitle(paneKeys()[i]);
    const auto &category = categoryStates[i];
    *filtered = !category.nameFilter.empty();
    if (*filtered) {
        return [NSString
            stringWithFormat:@"%@ (filter: '%@') · %zu", name, Text(category.nameFilter), category.count];
    }
    return [NSString stringWithFormat:@"%@ (%zu visible)", name, category.count];
}
- (void)updateEqualizerPane {
    equalizerTool.state = equalizer ? NSControlStateValueOn : NSControlStateValueOff;
    if (!equalizer) {
        [self detachPanel:@"equalizer"];
        [dockView setEqualizerPane:nil];
        return;
    }
    LayoutHandle *handle = [LayoutHandle new];
    handle.app = self;
    handle.part = @"equalizer";
    handle.identifier = @"equalizerHeading";
    handle.toolTip = @"Drag to move the equalizer";
    EqualizerPane *pane = [EqualizerPane new];
    constexpr CGFloat bandWidth = 34;
    pane.minimum = NSMakeSize(std::max(equalizer.fittingSize.width, bandWidth * eqSliders.count),
                              ceil(equalizer.fittingSize.height));
    pane.heading = handle;
    pane.scroll = [NSScrollView new];
    pane.scroll.drawsBackground = NO;
    pane.scroll.hasVerticalScroller = YES;
    pane.scroll.hasHorizontalScroller = YES;
    pane.scroll.autohidesScrollers = YES;
    NSView *document = [NSView new];
    pane.scroll.documentView = document;
    equalizer.translatesAutoresizingMaskIntoConstraints = NO;
    [document addSubview:equalizer];
    [NSLayoutConstraint activateConstraints:@[
        [equalizer.leadingAnchor constraintEqualToAnchor:document.leadingAnchor],
        [equalizer.widthAnchor constraintEqualToAnchor:document.widthAnchor],
        [equalizer.centerYAnchor constraintEqualToAnchor:document.centerYAnchor],
    ]];
    [pane addSubview:handle];
    [pane addSubview:pane.scroll];
    [dockView setEqualizerPane:pane];
}
- (void)configureDocking {
    floating = [NSMutableDictionary dictionary];
    int index = 0;
    for (NSTableView *table in [@[ sidebar ] arrayByAddingObjectsFromArray:panes]) {
        LayoutHandle *header =
            [[LayoutHandle alloc] initWithFrame:NSMakeRect(0, 0, NSWidth(table.frame), headingHeight)];
        header.app = self;
        header.part = index ? paneKeys()[index - 1] : @"sources";
        if (index) {
            header.toolTip = @"Type to filter, Backspace to edit, or Escape to clear. Drag to move.";
            table.headerView = header;
        } else {
            header.toolTip = @"Drag to dock Sources or move it outside the window to float.";
            table.headerView = nil;
            header.frame = NSMakeRect(0, 0, NSWidth(table.bounds), table.rowHeight);
            header.autoresizingMask = NSViewWidthSizable;
            [table addSubview:header];
        }
        ++index;
    }
    LayoutHandle *tabGrip = [LayoutHandle new];
    tabGrip.app = self;
    tabGrip.part = @"tabs";
    tabGrip.toolTip = @"Drag the tab bar to the top or bottom";
    [libraryBar installDragHandle:tabGrip];
    if ([appkit::Preferences()[@"TabsAtBottom"] boolValue]) {
        [self dockTabsAtBottom:YES];
    }
    LayoutHandle *grip = [[LayoutHandle alloc] initWithFrame:song.bounds];
    grip.app = self;
    grip.part = @"player";
    grip.toolTip = @"Drag playback to the top or bottom";
    grip.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [song addSubview:grip];
    if ([appkit::Preferences()[@"PlaybackAtTop"] boolValue]) {
        [self dockPlaybackAtTop:YES];
    }
}
- (BOOL)trackPane:(NSString *)part mouseDown:(NSEvent *)event {
    NSWindow *sourceWindow = event.window;
    NSPoint start = [sourceWindow convertPointToScreen:event.locationInWindow];
    NSPanel *panel = floating[part];
    CGFloat opacity = panel.alphaValue;
    NSPoint origin = panel.frame.origin;
    DockGuide *guide = nil;
    while (true) {
        NSEvent *next = [sourceWindow nextEventMatchingMask:trackingMask];
        if (cancelled(next)) {
            if (guide) {
                [guide removeFromSuperview];
                [NSCursor pop];
                panel.alphaValue = opacity;
                [panel setFrameOrigin:origin];
            }
            return YES;
        }
        if (next.type == NSEventTypeKeyDown) {
            continue;
        }
        NSPoint screen = [next.window convertPointToScreen:next.locationInWindow];
        CGFloat dx = screen.x - start.x, dy = screen.y - start.y;
        if (!guide) {
            if (next.type == NSEventTypeLeftMouseUp) {
                return NO;
            }
            if (std::max(std::abs(dx), std::abs(dy)) < dragThreshold) {
                continue;
            }
            [NSCursor.closedHandCursor push];
            guide = [[DockGuide alloc] initWithFrame:root.bounds];
            guide.dock = dockView;
            guide.part = part;
            [root addSubview:guide positioned:NSWindowAbove relativeTo:nil];
            if ([part isEqual:@"tabs"]) {
                guide.barArea = guide.bounds;
                guide.barHeight = NSHeight(libraryBar.bounds);
            } else if ([part isEqual:@"player"]) {
                /* playback sits between the library and the outer tab strip. */
                NSRect area = guide.bounds;
                CGFloat height = NSHeight(libraryBar.bounds);
                area.size.height -= height;
                area.origin.y = libraryBar.dockedAtBottom ? 0 : height;
                guide.barArea = area;
                guide.barHeight = NSHeight(transportContent.bounds);
            }
        }
        NSPoint point = [guide convertPoint:[window convertPointFromScreen:screen] fromView:nil];
        BOOL inside = NSPointInRect(screen, window.frame);
        [guide updateAt:point];
        if (panel) {
            /* keep the targets clear and the event coordinate system stable over the main window. */
            panel.alphaValue = inside ? 0 : opacity;
            if (!inside) {
                [panel setFrameOrigin:NSMakePoint(origin.x + dx, origin.y + dy)];
            }
        }
        if (next.type != NSEventTypeLeftMouseUp) {
            [guide displayIfNeeded];
            continue;
        }
        [NSCursor pop];
        [guide removeFromSuperview];
        if (!inside) {
            if (!panel && ![part isEqual:@"tabs"]) {
                [self floatPane:part at:screen];
            }
        } else if (auto edge = [guide commit]) {
            if ([part isEqual:@"tabs"]) {
                [self dockTabsAtBottom:*edge == DockEdge::Bottom];
            } else if ([part isEqual:@"player"]) {
                [self dockPlaybackAtTop:*edge == DockEdge::Top];
            } else {
                [self returnPane:part];
                [window layoutIfNeeded];
                [self layoutSearch];
            }
        } else if (panel) {
            [panel setFrameOrigin:NSMakePoint(origin.x + dx, origin.y + dy)];
        }
        panel.alphaValue = opacity;
        return YES;
    }
}
- (void)dockSourcesOnRight:(BOOL)right {
    [dockView movePane:Pane::Sources
                beside:std::nullopt
                  edge:right ? DockEdge::Right : DockEdge::Left
                commit:YES];
    [self returnPane:@"sources"];
    [window layoutIfNeeded];
    [self layoutSearch];
}
- (void)dockTabsAtBottom:(BOOL)bottom {
    if (libraryBar.dockedAtBottom == bottom) {
        return;
    }
    NSView *pane = libraryBar.superview;
    [pane removeFromSuperview];
    [root insertArrangedSubview:pane atIndex:bottom ? root.arrangedSubviews.count : 0];
    [pane.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
    libraryBar.dockedAtBottom = bottom;
    appkit::SetPreference(@"TabsAtBottom", @(bottom));
}
- (void)dockPlaybackAtTop:(BOOL)top {
    appkit::SetPreference(@"PlaybackAtTop", @(top));
    [self detachPanel:@"player"];
    [transport removeFromSuperview];
    NSUInteger index = [root.arrangedSubviews indexOfObject:dockView];
    [root insertArrangedSubview:transport atIndex:top ? index : index + 1];
    [transport.widthAnchor constraintEqualToAnchor:root.widthAnchor].active = YES;
}
- (void)toggleGenres:(id)sender {
    [self returnPane:@"category0"];
    dockView.showsGenres = !dockView.showsGenres;
}
- (void)resetLayout:(id)sender {
    [self dockTabsAtBottom:NO];
    [self dockPlaybackAtTop:NO];
    for (NSString *key in floating.allKeys) {
        [self returnPane:key];
    }
    if (equalizer) {
        [self showEqualizer:nil];
    }
    [dockView reset];
    [window layoutIfNeeded];
    [self layoutSearch];
}
- (void)floatPane:(NSString *)part at:(NSPoint)point {
    if (floating[part]) {
        return;
    }
    NSView *view = [part isEqual:@"player"] ? transport : [dockView viewForPart:part];
    NSSize size = view.frame.size;
    [view removeFromSuperview];
    dockView.needsLayout = YES;
    DockPanel *panel = [[DockPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, std::max(floatingMinWidth, size.width),
                                       std::max(floatingMinHeight, size.height))
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    floating[part] = panel;
    panel.title = paneTitle(part);
    panel.app = self;
    panel.part = part;
    panel.contentView = view;
    if (view == sideView) {
        [self layoutSearch];
    }
    [panel setFrameTopLeftPoint:point];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(floatingClosed:)
                                               name:NSWindowWillCloseNotification
                                             object:panel];
    ShowWindow(panel);
}
- (void)floatingClosed:(NSNotification *)note {
    DockPanel *panel = note.object;
    [self returnPane:panel.part];
}
- (void)detachPanel:(NSString *)part {
    NSPanel *panel = floating[part];
    if (panel) {
        [NSNotificationCenter.defaultCenter removeObserver:self
                                                      name:NSWindowWillCloseNotification
                                                    object:panel];
        [panel orderOut:nil];
        panel.contentView = nil;
        [floating removeObjectForKey:part];
    }
}
- (void)returnPane:(NSString *)part {
    if (!floating[part]) {
        return;
    }
    if ([part isEqual:@"player"]) {
        [self dockPlaybackAtTop:[appkit::Preferences()[@"PlaybackAtTop"] boolValue]];
        return;
    }
    [self detachPanel:part];
    NSView *view = [dockView viewForPart:part];
    view.autoresizingMask = NSViewNotSizable;
    [dockView addSubview:view];
    dockView.needsLayout = YES;
    [window layoutIfNeeded];
    [self layoutSearch];
}
@end
