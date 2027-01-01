#import "LibraryEditor.h"
#include <algorithm>

namespace appkit {
    void ConfigureLibraryTabList(NSTableView *list, NSString *identifier, NSString *label) {
        list.identifier = identifier;
        [list setAccessibilityLabel:label];
        NSTableColumn *toggle = [[NSTableColumn alloc] initWithIdentifier:tabCheckboxColumn];
        toggle.resizingMask = NSTableColumnNoResizing;
        toggle.minWidth = [NSButton checkboxWithTitle:@"" target:nil action:nil].fittingSize.width;
        toggle.width = toggle.minWidth + 6;
        [list addTableColumn:toggle];
    }

    NSString *TrimLibraryField(NSString *value) {
        return [value stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
    }

    NSScrollView *LibraryListPane(NSTableView *table, CGFloat minimumWidth, NSInteger visibleRows) {
        constexpr CGFloat minimumRowHeight = 28;
        table.headerView = nil;
        table.style = NSTableViewStyleFullWidth;
        table.allowsEmptySelection = NO;
        table.intercellSpacing = NSMakeSize(4, 0);
        table.rowHeight =
            std::max({ minimumRowHeight, [NSTextField labelWithString:table.accessibilityLabel].fittingSize.height + 8,
                [NSButton checkboxWithTitle:@"" target:nil action:nil].fittingSize.height + 8 });
        NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"label"];
        column.resizingMask = NSTableColumnAutoresizingMask;
        [table addTableColumn:column];
        NSScrollView *pane = [NSScrollView new];
        pane.borderType = NSBezelBorder;
        pane.hasVerticalScroller = YES;
        pane.autohidesScrollers = YES;
        pane.documentView = table;
        const auto size = [NSScrollView frameSizeForContentSize:NSMakeSize(minimumWidth, visibleRows * table.rowHeight)
                                        horizontalScrollerClass:Nil
                                          verticalScrollerClass:NSScroller.class
                                                     borderType:pane.borderType
                                                    controlSize:pane.verticalScroller.controlSize
                                                  scrollerStyle:pane.scrollerStyle];
        [pane.widthAnchor constraintGreaterThanOrEqualToConstant:size.width].active = YES;
        if (visibleRows) {
            [pane.heightAnchor constraintGreaterThanOrEqualToConstant:size.height].active = YES;
        }
        return pane;
    }

    NSTableCellView *LibraryLabelCell(NSString *title, NSLineBreakMode mode) {
        NSTextField *text = [NSTextField labelWithString:title];
        text.lineBreakMode = mode;
        text.toolTip = title;
        text.translatesAutoresizingMaskIntoConstraints = NO;
        NSTableCellView *cell = [NSTableCellView new];
        [cell addSubview:text];
        cell.textField = text;
        [NSLayoutConstraint activateConstraints:@[
            [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor],
            [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-4],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor]
        ]];
        return cell;
    }
}
