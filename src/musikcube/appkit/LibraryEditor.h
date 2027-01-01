#import <AppKit/AppKit.h>

namespace appkit {
    inline NSString *const tabCheckboxColumn = @"visible";

    NSString *TrimLibraryField(NSString *text);
    void ConfigureLibraryTabList(NSTableView *list, NSString *identifier, NSString *label);
    NSScrollView *LibraryListPane(NSTableView *table, CGFloat minimumWidth, NSInteger visibleRows);
    NSTableCellView *LibraryLabelCell(NSString *title, NSLineBreakMode mode);
}
