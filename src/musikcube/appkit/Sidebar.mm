#import "Browser.h"
#import "SidebarMotion.h"
#import <QuartzCore/QuartzCore.h>

#ifdef APPKIT_TEST
extern std::optional<double> sidebarTestTime;
#endif

namespace {
using Row = SourcePaneRow;
using Key = decltype(Row{}.Key());
using appkit::SidebarGlyph;
constexpr CGFloat selectionBandPixels = 12, iconGap = 4;
constexpr CGFloat actionInset = 2;
constexpr NSInteger globalPlaylistTag = -1;

NSRect actionRect(NSRect row, bool beforeChevron) {
    CGFloat width = appkit::sidebarButtonWidth;
    CGFloat right = NSMaxX(row) - actionInset - appkit::ControlStyle::current().sidebarInset;
    return NSMakeRect(right - (beforeChevron ? 2 : 1) * width, NSMinY(row), width, NSHeight(row));
}
} // namespace

@interface SidebarButton : NSButton
@property(nonatomic) SidebarGlyph glyph;
@property(nonatomic) CGFloat hover;
@end

@implementation SidebarButton
- (BOOL)isFlipped {
    return YES;
}
- (void)drawRect:(NSRect)dirty {
    appkit::ControlStyle::current().drawSidebarButton(self.bounds, self.glyph, self.hover, self.highlighted);
}
@end

@implementation SourceTable {
    NSTrackingArea *hoverArea;
    NSTimer *timer;
    double frameTime;
    appkit::Crossfade<Key> selection, hover;
    appkit::Crossfade<std::pair<Key, bool>> hotButton;
    std::map<int32_t, appkit::Transition> branches;
    NSMutableDictionary<NSNumber *, SidebarButton *> *adds, *chevrons;
    NSPoint pointer;
    BOOL inside;
}

- (Browser *)browser {
    return (Browser *)self.dataSource;
}
- (void)draggingExited:(id<NSDraggingInfo>)sender {
    self.browser.queueDropTarget = NO;
    [super draggingExited:sender];
}
- (CGFloat)tableView:(NSTableView *)table heightOfRow:(NSInteger)row {
    const auto *entry = [self.browser sidebarEntryAtRow:row];
    if (entry && entry->indented && entry->kind == Row::Playlist) {
        auto it = branches.find(entry->parent);
        if (it != branches.end()) {
            /* reveal a single continuous strip of children. only its last visible row is clipped. */
            double visible = it->second.Value(frameTime) * entry->childCount - entry->childIndex;
            /* AppKit requires positive delegate heights, even for fully clipped rows.
            keep the sum of their heights below a point for the entire branch. */
            return std::max(0.01 / entry->childCount,
                            round(appkit::sidebarRowHeight * std::clamp(visible, 0., 1.)));
        }
    }
    return appkit::sidebarRowHeight;
}
- (BOOL)tableView:(NSTableView *)table shouldSelectRow:(NSInteger)row {
    return [self.browser tableView:table shouldSelectRow:row];
}
- (void)tableViewSelectionDidChange:(NSNotification *)note {
    [self.browser tableViewSelectionDidChange:note];
}
- (void)toggleClickedSource:(NSButton *)button {
    int32_t identity = (int32_t)button.tag;
    [self.window makeFirstResponder:self];
    [self.browser toggleSource:identity];
}
- (void)mouseDown:(NSEvent *)event {
    NSInteger row = [self rowAtPoint:[self convertPoint:event.locationInWindow fromView:nil]];
    const auto *item = [self.browser sidebarEntryAtRow:row];
    if (self.enabled && item && item->kind == Row::Search) {
        [self.browser find:nil];
        return;
    }
    if (self.enabled && item && item->kind == Row::Source &&
        !(event.modifierFlags & NSEventModifierFlagControl)) {
        int32_t identity = item->id;
        [self.window makeFirstResponder:self];
        [self.browser toggleSource:identity];
        return;
    }
    if (self.enabled && item && item->kind == Row::Playlist &&
        [self.window.firstResponder isKindOfClass:NSTextView.class] &&
        !(event.modifierFlags & NSEventModifierFlagControl)) {
        auto key = item->Key();
        [self.window makeFirstResponder:self];
        for (NSInteger i = 0; i < self.numberOfRows; ++i) {
            const auto *current = [self.browser sidebarEntryAtRow:i];
            if (current && current->Key() == key) {
                [self selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
                break;
            }
        }
        return;
    }
    [super mouseDown:event];
}
- (void)keyDown:(NSEvent *)event {
    const auto *item = [self.browser sidebarEntryAtRow:self.selectedRow];
    NSString *key = event.charactersIgnoringModifiers;
    if (item && item->kind == Row::Source && ([key isEqual:@" "] || [key isEqual:@"\r"])) {
        if (!event.isARepeat) {
            [self.browser toggleSource:item->id];
        }
        return;
    }
    [super keyDown:event];
}
- (void)resetAnimations {
    [timer invalidate];
    timer = nil;
    branches.clear();
    selection = {};
    hover = {};
    hotButton = {};
    inside = NO;
}
- (double)motionTime {
#ifdef APPKIT_TEST
    if (sidebarTestTime) {
        return *sidebarTestTime;
    }
#endif
    return self.window.visible && AnimateWindow(self.window) ? CACurrentMediaTime() : 0;
}
- (void)startFrames {
    self.needsDisplay = YES;
    if (!timer && [self motionTime]) {
        __weak SourceTable *weak = self;
        timer = [NSTimer timerWithTimeInterval:1.0 / 60
                                       repeats:YES
                                         block:^(NSTimer *tick) {
                                             SourceTable *table = weak;
                                             if (table) {
                                                 [table advanceFrame];
                                             } else {
                                                 [tick invalidate];
                                             }
                                         }];
        [NSRunLoop.mainRunLoop addTimer:timer forMode:NSRunLoopCommonModes];
    }
}
- (void)advanceFrame {
    frameTime = [self motionTime] ?: DBL_MAX;
    if (!branches.empty()) {
        bool finished = false;
        for (auto it = branches.begin(); it != branches.end();) {
            if (it->second.Finished(frameTime)) {
                it = branches.erase(it);
                finished = true;
            } else {
                ++it;
            }
        }
        if (finished) {
            /* retire clipped children only once their branch has closed. */
            [self.browser reloadSidebar];
        } else {
            NSMutableIndexSet *moving = [NSMutableIndexSet indexSet];
            for (NSInteger i = 0; i < self.numberOfRows; ++i) {
                const auto *item = [self.browser sidebarEntryAtRow:i];
                if (item && item->kind == Row::Source && branches.count(item->id)) {
                    [moving addIndexesInRange:NSMakeRange(i + 1, item->childCount)];
                }
                if (item && item->kind == Row::Heading && item->index == appkit::playlistHeading) {
                    break;
                }
            }
            [NSAnimationContext
                runAnimationGroup:^(NSAnimationContext *context) {
                    context.duration = 0;
                    [self noteHeightOfRowsWithIndexesChanged:moving];
                }
                completionHandler:nil];
            [self.browser layoutPlaylistControls];
        }
    } else {
        [self updateButtons];
    }
    /* moving a row under the pointer can start a fade on the last branch frame. */
    bool changing = selection.Advance(frameTime);
    changing |= hover.Advance(frameTime);
    changing |= hotButton.Advance(frameTime);
    self.needsDisplay = YES;
    if (!changing && branches.empty()) {
        [timer invalidate];
        timer = nil;
    }
}
- (void)toggleBranch:(int32_t)identity expanded:(BOOL)expanded {
    frameTime = [self motionTime];
    if (!frameTime) {
        branches.erase(identity);
        return;
    }
    auto it = branches.find(identity);
    double from = it == branches.end() ? !expanded : it->second.Value(frameTime);
    branches.insert_or_assign(identity, appkit::Transition(from, expanded, frameTime, appkit::branchDuration));
    [self startFrames];
}
- (BOOL)animatingBranch:(int32_t)identity {
    return branches.count(identity) != 0;
}
- (void)syncSelection {
    const auto *item = [self.browser sidebarEntryAtRow:self.selectedRow];
    frameTime = [self motionTime];
    double duration = frameTime ? appkit::ControlStyle::current().selectionFade : 0;
    selection.Select(item ? std::optional(item->Key()) : std::nullopt, frameTime, duration);
    if (selection.Advance(frameTime)) {
        [self startFrames];
    } else {
        self.needsDisplay = YES;
    }
}
- (void)viewDidMoveToSuperview {
    [super viewDidMoveToSuperview];
    NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
    [center removeObserver:self name:NSViewBoundsDidChangeNotification object:nil];
    if (self.superview) {
        [center addObserver:self
                   selector:@selector(viewportChanged:)
                       name:NSViewBoundsDidChangeNotification
                     object:self.superview];
    }
}
- (void)viewportChanged:(NSNotification *)note {
    if (inside) {
        [self updateHover];
    }
}
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (!hoverArea) {
        hoverArea =
            [[NSTrackingArea alloc] initWithRect:NSZeroRect
                                         options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
                                                 NSTrackingActiveInActiveApp | NSTrackingInVisibleRect
                                           owner:self
                                        userInfo:nil];
        [self addTrackingArea:hoverArea];
    }
}
- (void)updateHover {
    auto point = [self convertPoint:pointer fromView:nil];
    NSInteger row = inside && NSPointInRect(point, self.visibleRect) ? [self rowAtPoint:point] : -1;
    const auto *item = [self.browser sidebarEntryAtRow:row];
    std::optional<Key> next;
    std::optional<std::pair<Key, bool>> button;
    if (item) {
        if ([self tableView:self shouldSelectRow:row] ||
            (item->kind == Row::Search && self.browser.showsSearchPrompt)) {
            next = item->Key();
        }
        if (item->kind == Row::Source ||
            (item->kind == Row::Heading && item->index == appkit::playlistHeading)) {
            bool chevron = item->kind == Row::Source && item->childCount;
            NSRect rect = [self rectOfRow:row];
            if (chevron && NSPointInRect(point, actionRect(rect, false))) {
                button = {item->Key(), true};
            } else if ([self.browser canWritePlaylists] && NSPointInRect(point, actionRect(rect, chevron))) {
                button = {item->Key(), false};
            }
        }
    }
    double now = [self motionTime];
    double duration = now ? appkit::hoverDuration : 0;
    hover.Select(next, now, duration);
    hotButton.Select(button, now, duration);
    [self updateButtons];
    if (hover.Advance(now) || hotButton.Advance(now)) {
        [self startFrames];
    } else {
        self.needsDisplay = YES;
    }
}
- (void)mouseEntered:(NSEvent *)event {
    [self mouseMoved:event];
}
- (void)mouseMoved:(NSEvent *)event {
    inside = YES;
    pointer = event.locationInWindow;
    [self updateHover];
}
- (void)mouseExited:(NSEvent *)event {
    inside = NO;
    [self updateHover];
}
- (SidebarButton *)buttonForSource:(NSNumber *)identity chevron:(BOOL)chevron {
    auto buttons = chevron ? chevrons : adds;
    SidebarButton *button = buttons[identity];
    if (!button) {
        button = [SidebarButton new];
        button.bordered = NO;
        button.title = @"";
        button.tag = identity.integerValue;
        button.target = chevron ? (id)self : self.browser;
        button.action = chevron ? @selector(toggleClickedSource:) : @selector(choosePlaylistType:);
        button.autoresizingMask = NSViewMinXMargin;
        [self addSubview:button];
        buttons[identity] = button;
    }
    button.hidden = NO;
    return button;
}
- (NSButton *)addButtonForSource:(int32_t)identity {
    return adds[@(identity)];
}
- (void)layoutActions {
    if (!adds) {
        adds = [NSMutableDictionary dictionary];
        chevrons = [NSMutableDictionary dictionary];
        _globalPlaylistAdd = [self buttonForSource:@(globalPlaylistTag) chevron:NO];
        _globalPlaylistAdd.accessibilityLabel = @"New global playlist";
    }
    for (NSButton *button in adds.allValues) {
        button.hidden = YES;
    }
    for (NSButton *button in chevrons.allValues) {
        button.hidden = YES;
    }
    BOOL writable = [self.browser canWritePlaylists];
    _globalPlaylistAdd.enabled = writable;
    for (NSInteger i = 0; i < self.numberOfRows; ++i) {
        const auto *item = [self.browser sidebarEntryAtRow:i];
        if (!item) {
            continue;
        }
        if (item->kind == Row::Heading && item->index == appkit::playlistHeading) {
            _globalPlaylistAdd.frame = actionRect([self rectOfRow:i], false);
            _globalPlaylistAdd.hidden = !writable;
            break;
        } else if (item->kind == Row::Source) {
            NSRect rect = [self rectOfRow:i];
            if (item->childCount) {
                SidebarButton *arrow = [self buttonForSource:@(item->id) chevron:YES];
                arrow.glyph = item->expanded ? SidebarGlyph::Down : SidebarGlyph::Right;
                arrow.frame = actionRect(rect, false);
                arrow.accessibilityLabel =
                    [NSString stringWithFormat:@"%@ %@", item->expanded ? @"Collapse" : @"Expand", item->title];
            }
            if (writable) {
                SidebarButton *add = [self buttonForSource:@(item->id) chevron:NO];
                add.frame = actionRect(rect, item->childCount != 0);
                add.accessibilityLabel = [@"New playlist in " stringByAppendingString:item->title];
            }
        }
    }
    [self updateHover];
}
- (void)updateButtons {
    for (NSNumber *identity in adds) {
        SidebarButton *button = adds[identity];
        if (!button.hidden) {
            bool global = button == _globalPlaylistAdd;
            Key key{global ? Row::Heading : Row::Source, global ? 0 : identity.longLongValue, false};
            button.alphaValue = global ? 1 : hover.Value(key, frameTime);
            button.hover = hotButton.Value({key, false}, frameTime);
            button.needsDisplay = YES;
        }
    }
    for (NSNumber *identity in chevrons) {
        SidebarButton *button = chevrons[identity];
        if (!button.hidden) {
            Key key{Row::Source, identity.longLongValue, false};
            button.hover = hotButton.Value({key, true}, frameTime);
            button.needsDisplay = YES;
        }
    }
}
- (void)drawRow:(NSInteger)row clipRect:(NSRect)clip {
    const auto *item = [self.browser sidebarEntryAtRow:row];
    if (!item) {
        return;
    }
    NSRect rect = [self rectOfRow:row];
    [NSGraphicsContext saveGraphicsState];
    NSRectClip(rect);
    if (item->indented) {
        rect.size.height = appkit::sidebarRowHeight;
    }
    [self drawEntry:*item inRect:rect selected:[self isRowSelected:row]];
    [NSGraphicsContext restoreGraphicsState];
}
- (void)drawEntry:(const Row &)entry inRect:(NSRect)rect selected:(BOOL)selected {
    const auto &style = appkit::ControlStyle::current();
    BOOL heading = entry.kind == Row::Heading;
    CGFloat bandWidth = [self convertSizeFromBacking:NSMakeSize(selectionBandPixels, 0)].width;
    BOOL dropTarget = entry.kind == Row::Queue && self.browser.queueDropTarget;
    CGFloat indent = entry.indented ? appkit::playlistIndent : 0;
    CGFloat over = hover.Value(entry.Key(), frameTime);
    CGFloat opacity = selection.Value(entry.Key(), frameTime);
    CGFloat left = indent + style.drawRow(rect, {heading, selected, dropTarget, opacity, over, indent,
                                                 bandWidth, iconGap});
    if (dropTarget) {
        NSColor *accent = ThemeColor(@"accent");
        [[accent colorWithAlphaComponent:.22] setFill];
        NSRectFillUsingOperation(rect, NSCompositingOperationSourceOver);
        [accent setFill];
        NSFrameRectWithWidth(rect, 2);
    }
    if (entry.kind == Row::Search && !self.browser.showsSearchPrompt) {
        return;
    }
    if (entry.icon) {
        [ThemeIcon(entry.icon) drawInRect:NSMakeRect(left, floor(NSMidY(rect)) - appkit::iconSize / 2,
                                                     appkit::iconSize, appkit::iconSize)
                                 fromRect:NSZeroRect
                                operation:NSCompositingOperationSourceOver
                                 fraction:1
                           respectFlipped:YES
                                    hints:nil];
        left += appkit::iconSize + iconGap;
    }
    NSMutableParagraphStyle *paragraph = [NSMutableParagraphStyle new];
    paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
    NSDictionary *attrs = @{
        NSFontAttributeName : heading || selected ? [NSFont boldSystemFontOfSize:appkit::bodyFontSize]
                                                  : [NSFont systemFontOfSize:appkit::bodyFontSize],
        NSForegroundColorAttributeName : style.sidebarText(selected),
        NSParagraphStyleAttributeName : paragraph
    };
    CGFloat h = [entry.title sizeWithAttributes:attrs].height;
    CGFloat right = NSMaxX(rect);
    if (entry.kind == Row::Source) {
        bool add = [self.browser canWritePlaylists] && over > 0;
        if (entry.childCount || add) {
            right = NSMinX(actionRect(rect, entry.childCount && add));
        }
    } else if (heading && entry.index == appkit::playlistHeading && !_globalPlaylistAdd.hidden) {
        right = NSMinX(_globalPlaylistAdd.frame);
    }
    [entry.title
            drawInRect:NSMakeRect(left, floor(NSMidY(rect) - h / 2), std::max(0., right - left - iconGap), h)
        withAttributes:attrs];
}
@end
