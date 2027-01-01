#import <AppKit/AppKit.h>

#include <vector>

@class Browser;

enum class TabKind { Local, LocalDaemon, RemoteStream, RemoteControl };

struct LibraryTab {
    NSString *identifier;
    NSString *title;
    NSString *offlineReason = nil;
    TabKind kind = TabKind::Local;
};

NSButton *MakeAddButton(NSString *label, id target, SEL action);

@interface LibraryBar : NSStackView
@property(nonatomic) BOOL dockedAtBottom;
- (void)installDragHandle:(NSView *)handle;
- (instancetype)initWithTarget:(Browser *)browser buttons:(NSArray<NSButton *> *)buttons;
/* zero starts a scan. nil restores the ordinary tab. */
- (void)setScanCount:(NSNumber *)count forLibrary:(NSString *)identifier;
- (void)displayTabs:(const std::vector<LibraryTab> &)items selected:(NSInteger)selected;
@end
