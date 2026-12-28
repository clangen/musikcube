#import "Browser.h"
#import "SmartRuleTable.h"
#include <cmath>

namespace {
using smart::Rule;
constexpr CGFloat ruleHeight = 30;
constexpr CGFloat headerGap = 4;
constexpr CGFloat inset = 6;
constexpr CGFloat indent = 13;
constexpr int maxVisualDepth = 6;
constexpr CGFloat removeWidth = 28;
constexpr CGFloat minimumNegateWidth = 52;
constexpr CGFloat negateGap = 4;
constexpr CGFloat valueGap = 8;
constexpr CGFloat preferredFieldWidth = 140;
constexpr CGFloat minimumValueWidth = 90;
constexpr CGFloat fieldGap = 5;
constexpr CGFloat minimumTestWidth = 138;
constexpr CGFloat testGap = 7;
constexpr CGFloat minimumModeWidth = 126;
constexpr CGFloat groupGap = 2;
constexpr CGFloat captionInset = 4;
constexpr CGFloat invalidRadius = 3;
constexpr CGFloat invalidOpacity = 0.12;
constexpr NSInteger noRating = -1;
/* outside years 1–9999 display exact seconds instead of rounding in the picker. */
constexpr int64_t firstPickerSecond = -62135596800LL;
constexpr int64_t lastPickerSecond = 253402300799LL;

struct Row {
    Rule *rule;
    Rule *parent;
    int depth;
};

void flatten(std::vector<Row> &rows, Rule *rule, Rule *parent, int depth) {
    rows.push_back({rule, parent, depth});
    for (auto &child : rule->children) {
        flatten(rows, child.get(), rule, depth + 1);
    }
}

NSString *fieldName(const std::string &key) {
    if (key.rfind("tag:", 0) == 0) {
        return Text(key);
    }
    return [[Text(key) stringByReplacingOccurrencesOfString:@"_" withString:@" "] capitalizedString];
}

NSString *testName(mc_predicate_op op) {
    static NSString *const titles[] = {
        @"Match all",       @"Match any",   @"Not",        @"All tracks",     @"is",
        @"contains",        @"starts with", @"is missing", @"is less than",   @"is at most",
        @"is greater than", @"is at least", @"is before",  @"is on or after", @"is in the last",
        @"is older than"};
    return size_t(op) < std::size(titles) ? titles[op] : @"Unsupported";
}

NSPopUpButton *popup() { return [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO]; }

void identify(NSControl *view, NSString *identifier, NSString *name) {
    view.identifier = identifier;
    view.accessibilityLabel = name;
    view.toolTip = name;
}
} // namespace

@interface SmartRuleTable () <NSTableViewDataSource, NSTableViewDelegate>
- (void)addTo:(Rule *)group nested:(BOOL)nested;
- (void)remove:(Row)row;
- (void)changed;
- (BOOL)unfiltered;
- (void)requireRowWidth:(CGFloat)width;
@end

@interface SmartRuleRow : NSTableCellView <NSMenuDelegate, NSTextFieldDelegate>
- (void)bind:(Row)item
      inView:(SmartRuleTable *)view
      schema:(const api::TrackPredicateQuerySchema &)fields
      pinned:(BOOL)pinned;
- (void)markInvalid:(const Rule *)invalid;
- (void)setEditable:(BOOL)enabled;
@end

@implementation SmartRuleRow {
    __weak SmartRuleTable *owner;
    const api::TrackPredicateQuerySchema *schema;
    Row row;
    NSPopUpButton *field, *test, *rating;
    NSTextField *input, *unit, *caption;
    NSDatePicker *date;
    NSButton *negate, *add, *group, *remove, *chooseDate;
}

- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.identifier = @"smartRule";
        field = popup();
        field.menu.delegate = self;
        test = popup();
        rating = popup();
        input = [NSTextField textFieldWithString:@""];
        input.delegate = self;
        unit = [NSTextField labelWithString:@""];
        unit.identifier = @"ruleUnit";
        unit.textColor = NSColor.secondaryLabelColor;
        caption = [NSTextField labelWithString:@""];
        date = [NSDatePicker new];
        date.datePickerStyle = NSDatePickerStyleTextFieldAndStepper;
        date.datePickerElements = NSDatePickerElementFlagYearMonthDay | NSDatePickerElementFlagHourMinuteSecond;
        date.timeZone = NSTimeZone.localTimeZone;
        chooseDate = [NSButton buttonWithTitle:@"Choose date…" target:self action:@selector(change:)];
        negate = [NSButton checkboxWithTitle:@"Not" target:self action:@selector(change:)];
        add = [NSButton buttonWithTitle:@"+ Rule" target:self action:@selector(change:)];
        group = [NSButton buttonWithTitle:@"+ Group" target:self action:@selector(change:)];
        remove = [NSButton buttonWithTitle:@"−" target:self action:@selector(change:)];
        identify(field, @"field", @"Field");
        identify(test, @"test", @"Comparison");
        identify(input, @"value", @"Value");
        identify(rating, @"rating", @"Rating");
        identify(date, @"date", @"Local date and time");
        identify(chooseDate, @"chooseDate", @"Choose date and time");
        identify(negate, @"negate", @"Not");
        identify(add, @"addRule", @"Add rule");
        identify(group, @"addGroup", @"Add group");
        identify(remove, @"removeRule", @"Remove rule");
        for (NSControl *control in
             @[ negate, field, test, input, rating, date, chooseDate, add, group, remove, unit, caption ]) {
            control.controlSize = NSControlSizeSmall;
            control.font = [NSFont systemFontOfSize:appkit::bodyFontSize];
            if (control != input && control != unit && control != caption) {
                control.target = self;
                control.action = @selector(change:);
            }
            [self addSubview:control];
        }
    }
    return self;
}

- (void)setEditable:(BOOL)enabled {
    for (NSControl *control in self.subviews) {
        control.enabled = enabled;
    }
}

- (void)markInvalid:(const Rule *)invalid {
    self.wantsLayer = YES;
    self.layer.cornerRadius = invalidRadius;
    self.layer.backgroundColor = invalid && row.rule == invalid
                                     ? [NSColor.systemRedColor colorWithAlphaComponent:invalidOpacity].CGColor
                                     : NSColor.clearColor.CGColor;
}

- (void)addField:(const std::string &)key {
    /* different keys can have identical display names. NSPopUpButton deduplicates by title. */
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:fieldName(key) action:nil keyEquivalent:@""];
    item.representedObject = Text(key);
    [field.menu addItem:item];
}

/* custom libraries may have thousands of tag keys. build this menu only when opened. */
- (void)menuNeedsUpdate:(NSMenu *)menu {
    if (menu != field.menu || !row.rule || !owner || field.numberOfItems > 1) {
        return;
    }
    auto &key = row.rule->field;
    [field removeAllItems];
    NSInteger selected = -1;
    for (const auto &entry : schema->fields) {
        if (entry.key == key) {
            selected = field.numberOfItems;
        }
        [self addField:entry.key];
    }
    if (selected < 0) {
        selected = field.numberOfItems;
        [self addField:key];
    }
    [field selectItemAtIndex:selected];
}

- (void)bind:(Row)item
      inView:(SmartRuleTable *)view
      schema:(const api::TrackPredicateQuerySchema &)fields
      pinned:(BOOL)pinned {
    owner = view;
    schema = &fields;
    row = item;
    for (NSView *control in self.subviews) {
        control.hidden = YES;
    }
    auto *rule = row.rule;
    self.needsLayout = YES;
    self.accessibilityLabel = [NSString
        stringWithFormat:@"%@, level %d", !rule || rule->Group() ? @"Rule group" : fieldName(rule->field),
                         row.depth + 1];
    if (!pinned) {
        remove.hidden = NO;
        remove.accessibilityLabel = rule->Group() ? @"Remove group" : @"Remove rule";
    }
    if (rule) {
        negate.hidden = NO;
        negate.state = rule->negations % 2 ? NSControlStateValueOn : NSControlStateValueOff;
    }
    [test removeAllItems];
    if (pinned || rule->Group()) {
        if (rule) {
            identify(test, @"groupMode", @"Match rules");
            for (auto op : {MC_PRED_ALL, MC_PRED_ANY}) {
                [test addItemWithTitle:testName(op)];
                test.lastItem.tag = op;
            }
            [test selectItemWithTag:rule->op];
            test.hidden = NO;
        } else {
            caption.stringValue = [view unfiltered] ? @"All tracks" : @"Rules";
            caption.hidden = NO;
        }
        add.hidden = group.hidden = NO;
        return;
    }
    if (rule->op == MC_PRED_MATCH_ALL) {
        caption.stringValue = @"All tracks";
        caption.hidden = NO;
        return;
    }
    [field removeAllItems];
    [self addField:rule->field];
    field.hidden = NO;
    field.toolTip = field.title;
    identify(test, @"test", @"Comparison");
    for (auto &choice : fields.TestsFor(rule->field)) {
        [test addItemWithTitle:testName(choice.op)];
        test.lastItem.tag = choice.op;
    }
    test.hidden = NO;
    auto spec = fields.FindTest(rule->field, rule->op);
    if (!spec) {
        [test addItemWithTitle:@"Unsupported"];
        [test selectItemAtIndex:test.numberOfItems - 1];
        return;
    }
    [test selectItemWithTag:rule->op];
    auto number = smart::Number(rule->value);
    if (spec->operand == MC_OPERAND_NONE) {
        return;
    }
    if (spec->operand == MC_OPERAND_RATING) {
        [rating removeAllItems];
        [rating addItemWithTitle:@"Choose rating…"];
        rating.lastItem.tag = noRating;
        for (int n = 0; n <= MC_TRACK_RATING_MAX; ++n) {
            if (n >= spec->minimum && n <= spec->maximum) {
                [rating addItemWithTitle:n ? [@"" stringByPaddingToLength:n withString:@"★" startingAtIndex:0]
                                           : @"Unrated"];
                rating.lastItem.tag = n;
            }
        }
        [rating selectItemWithTag:number.value_or(noRating)];
        rating.hidden = NO;
    } else if (spec->operand == MC_OPERAND_UTC_SECONDS) {
        if (number && *number >= firstPickerSecond && *number <= lastPickerSecond) {
            date.dateValue = [NSDate dateWithTimeIntervalSince1970:*number];
            date.hidden = NO;
        } else if (!number) {
            chooseDate.hidden = NO;
        } else {
            caption.stringValue = [NSString stringWithFormat:@"%@ UTC seconds", Text(rule->value)];
            caption.hidden = NO;
        }
    } else {
        input.stringValue = Text(rule->value);
        NSString *units = spec->operand == MC_OPERAND_DAYS      ? @"days"
                          : spec->operand == MC_OPERAND_SECONDS ? @"seconds"
                                                                : @"";
        if (units.length) {
            unit.stringValue = units;
            unit.hidden = NO;
        }
        input.accessibilityLabel = units.length ? units : @"Value";
        input.placeholderString = spec->operand == MC_OPERAND_TEXT ? @"Text" : @"Number";
        input.hidden = NO;
    }
}

/* measure after binding the menu choices. resizing a row must never replace
the text or selection in a live field editor. */
- (void)layout {
    [super layout];
    auto place = [](NSControl *control, CGFloat x, CGFloat width) {
        CGFloat height = control.intrinsicContentSize.height;
        control.frame = NSMakeRect(x, floor((ruleHeight - height) / 2), width, height);
    };

    /* AppKit's intrinsic width excludes a label's alignment insets.
    manually positioned controls need the entire cell. */
    auto labelWidth = [](NSTextField *label) { return ceil(label.cell.cellSize.width); };
    CGFloat x = inset + std::min(row.depth, maxVisualDepth) * indent;
    auto trailingEdge = [&](CGFloat required) {
        CGFloat width = NSWidth(self.bounds);
        if (remove.hidden) {
            return width - inset;
        }
        CGFloat minimum = required + valueGap + removeWidth + inset;
        if (minimum > width) {
            width = ceil(minimum);
            [owner requireRowWidth:width];
        }
        CGFloat removeX = width - inset - removeWidth;
        place(remove, removeX, removeWidth);
        return removeX - valueGap;
    };

    if (!negate.hidden) {
        CGFloat width = std::max(minimumNegateWidth, negate.intrinsicContentSize.width);
        place(negate, inset, width);
        x += width + negateGap;
    }

    if (field.hidden) {
        NSControl *mode = test.hidden ? caption : test;
        if (mode.hidden) {
            return;
        }
        CGFloat measured = test.hidden ? labelWidth(caption) : test.intrinsicContentSize.width;
        CGFloat width = std::max(minimumModeWidth, measured);
        place(mode, x + (test.hidden ? captionInset : 0), width);
        if (!add.hidden) {
            x += width + inset;
            place(add, x, add.intrinsicContentSize.width);
            place(group, x + NSWidth(add.frame) + groupGap, group.intrinsicContentSize.width);
            trailingEdge(NSMaxX(group.frame));
        } else {
            trailingEdge(NSMaxX(mode.frame));
        }
        return;
    }

    NSControl *operand = nil;
    NSControl *candidates[] = { input, rating, date, chooseDate, caption };
    for (NSControl *candidate : candidates) {
        if (!candidate.hidden) {
            operand = candidate;
            break;
        }
    }

    /* opening the field menu adds every tag in the library. keep the width
    measured for the selected key so a long unrelated tag can't move the editor. */
    CGFloat measured = field.numberOfItems > 1 ? NSWidth(field.frame) : field.intrinsicContentSize.width;
    BOOL custom = [field.selectedItem.representedObject hasPrefix:@"tag:"];
    CGFloat fieldWidth = custom ? preferredFieldWidth : std::max(preferredFieldWidth, measured);
    CGFloat comparison = std::max(minimumTestWidth, test.intrinsicContentSize.width);
    CGFloat operandWidth = operand == caption ? labelWidth(caption) : operand.intrinsicContentSize.width;
    CGFloat reserved = operand ? std::max(minimumValueWidth, operandWidth) : 0;
    CGFloat units = unit.hidden ? 0 : labelWidth(unit) + inset;
    CGFloat fixed = x + fieldGap + comparison + testGap + reserved;
    CGFloat right = trailingEdge(fixed + fieldWidth + units);
    if (!unit.hidden) {
        place(unit, right - units + inset, units - inset);
        right -= units;
    }
    if (custom) {
        fieldWidth = std::clamp(measured, preferredFieldWidth, std::max(preferredFieldWidth, right - fixed));
    }
    place(field, x, fieldWidth);
    x += fieldWidth + fieldGap;
    place(test, x, comparison);
    x += comparison + testGap;

    if (operand) {
        CGFloat width = std::max(0., right - x);
        if (operand == chooseDate) {
            width = std::min(width, chooseDate.intrinsicContentSize.width);
        }
        place(operand, x, width);
    }
}

- (void)controlTextDidChange:(NSNotification *)note {
    if (owner.editable && note.object == input) {
        row.rule->value = input.stringValue.UTF8String;
        [owner changed];
    }
}

- (void)change:(NSControl *)sender {
    if (!owner.editable) {
        return;
    }
    auto *rule = row.rule;
    if (sender == remove) {
        [owner remove:row];
        return;
    }
    if (sender == add || sender == group) {
        [owner addTo:rule nested:sender == group];
        return;
    }
    if (sender == negate) {
        rule->negations ^= 1;
    } else if (sender == rating) {
        rule->value = rating.selectedTag < 0 ? "" : std::to_string(rating.selectedTag);
    } else if (sender == date) {
        rule->value = std::to_string(std::llround(date.dateValue.timeIntervalSince1970));
    } else if (rule->Group()) {
        rule->op = static_cast<mc_predicate_op>(test.selectedTag);
    } else {
        if (sender == chooseDate) {
            rule->value = std::to_string(std::llround(NSDate.date.timeIntervalSince1970));
        } else if (sender == field) {
            NSString *key = field.selectedItem.representedObject;
            if (key == nil || rule->field == key.UTF8String) {
                return;
            }
            rule->SetField(*schema, key.UTF8String);
        } else {
            rule->SetTest(*schema, static_cast<mc_predicate_op>(test.selectedTag));
        }
        [self bind:row inView:owner schema:*schema pinned:NO];
    }
    [owner changed];
}
@end

@implementation SmartRuleTable {
    smart::Draft *draft;
    const api::TrackPredicateQuerySchema *schema;
    void (^notify)(void);
    std::vector<Row> items;
    SmartRuleRow *header;
    NSTableView *table;
    const Rule *invalid;
}

- (instancetype)initWithFrame:(NSRect)frame
                        draft:(smart::Draft &)model
                       schema:(const api::TrackPredicateQuerySchema &)fields
                      changed:(void (^)(void))changed {
    if ((self = [super initWithFrame:frame])) {
        draft = &model;
        schema = &fields;
        notify = [changed copy];
        header = [[SmartRuleRow alloc]
            initWithFrame:NSMakeRect(0, frame.size.height - ruleHeight, frame.size.width, ruleHeight)];
        header.autoresizingMask = NSViewMinYMargin | NSViewWidthSizable;
        header.hidden = YES;
        [self addSubview:header];
        NSScrollView *scroll = [[NSScrollView alloc]
            initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height - ruleHeight - headerGap)];
        scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        scroll.hasHorizontalScroller = scroll.hasVerticalScroller = YES;
        scroll.autohidesScrollers = YES;
        scroll.borderType = NSBezelBorder;
        /* the scroll view has no clip width until its first layout. size the
        column from the actual viewport before allocating reusable cells. */
        [scroll layoutSubtreeIfNeeded];
        table = [[NSTableView alloc] initWithFrame:scroll.contentView.bounds];
        table.identifier = @"rules";
        table.accessibilityLabel = @"Playlist rules";
        table.headerView = nil;
        table.rowHeight = ruleHeight;
        table.intercellSpacing = NSZeroSize;
        table.usesAlternatingRowBackgroundColors = YES;
        if (@available(macOS 11, *)) {
            table.style = NSTableViewStylePlain;
        }
        NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"rule"];
        column.width = table.bounds.size.width;
        column.resizingMask = NSTableColumnAutoresizingMask;
        [table addTableColumn:column];
        table.delegate = self;
        table.dataSource = self;
        scroll.documentView = table;
        [self addSubview:scroll];
        [scroll layoutSubtreeIfNeeded];
        [table sizeLastColumnToFit];
    }
    return self;
}

/* a translated comparison and date picker can exceed the viewport together.
keep the widest row reachable without moving controls as rows are recycled. */
- (void)requireRowWidth:(CGFloat)width {
    NSTableColumn *column = table.tableColumns.firstObject;
    if (width > column.width) {
        /* setting the minimum first silently clamps the width without resizing live rows. */
        column.width = width;
        column.minWidth = width;
    }
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)sender {
    return items.size();
}
- (BOOL)tableView:(NSTableView *)sender shouldSelectRow:(NSInteger)index {
    return NO;
}
- (NSView *)tableView:(NSTableView *)sender viewForTableColumn:(NSTableColumn *)column row:(NSInteger)index {
    SmartRuleRow *cell = [sender makeViewWithIdentifier:@"smartRule" owner:self];
    if (!cell) {
        cell = [[SmartRuleRow alloc] initWithFrame:NSMakeRect(0, 0, column.width, ruleHeight)];
    }
    cell.frame = NSMakeRect(0, 0, column.width, ruleHeight);
    [cell bind:items.at(index) inView:self schema:*schema pinned:NO];
    [cell layoutSubtreeIfNeeded];
    [cell setEditable:self.editable];
    [cell markInvalid:invalid];
    return cell;
}

- (void)visitVisible:(void (^)(SmartRuleRow *))visit {
    visit(header);
    NSRange visible = [table rowsInRect:table.visibleRect];
    for (NSUInteger i = visible.location; i < NSMaxRange(visible); ++i) {
        visit([table viewAtColumn:0 row:i makeIfNecessary:NO]);
    }
}
- (void)setEditable:(BOOL)enabled {
    _editable = enabled;
    [self visitVisible:^(SmartRuleRow *view) {
        [view setEditable:enabled];
    }];
}
- (void)markInvalid:(const Rule *)rule {
    invalid = rule;
    [self visitVisible:^(SmartRuleRow *view) {
        [view markInvalid:rule];
    }];
}
- (BOOL)unfiltered {
    return draft->Unfiltered();
}
- (void)rebuild {
    invalid = nullptr;
    items.clear();
    auto root = draft->root.get();
    auto group = root && root->Group() ? root : nullptr;
    if (group) {
        for (auto &child : group->children) {
            flatten(items, child.get(), group, 0);
        }
    } else if (root && !draft->Unfiltered()) {
        flatten(items, root, nullptr, 0);
    }
    header.hidden = !root;
    [header bind:Row{group, nullptr, 0} inView:self schema:*schema pinned:YES];
    [header setEditable:self.editable];
}
- (void)reload {
    [self rebuild];
    [table reloadData];
    [self.window recalculateKeyViewLoop];
}
- (void)changed {
    notify();
}
- (void)addTo:(Rule *)group nested:(BOOL)nested {
    const size_t before = items.size();
    auto leaf = draft->Add(group, nested, *schema);
    [self rebuild];
    auto position = std::find_if(items.begin(), items.end(), [leaf](Row item) { return item.rule == leaf; });
    NSInteger index = position - items.begin();
    /* insert just this subtree. replacing sibling views would discard a live field editor. */
    [table insertRowsAtIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(index - (nested ? 1 : 0),
                                                                                  items.size() - before)]
                 withAnimation:NSTableViewAnimationEffectNone];
    if (![self.window.firstResponder isKindOfClass:NSTextView.class]) {
        [table scrollRowToVisible:index];
    }
    [self.window recalculateKeyViewLoop];
    [self changed];
}
- (void)remove:(Row)item {
    [self.window makeFirstResponder:nil];
    /* a standalone leaf gains a parent when its first sibling is inserted. */
    auto found =
        std::find_if(items.begin(), items.end(), [item](Row current) { return current.rule == item.rule; });
    if (found == items.end()) {
        return;
    }
    draft->Remove(found->parent, item.rule);
    [self reload];
    [self changed];
}
@end
