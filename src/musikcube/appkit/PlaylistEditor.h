#import <AppKit/AppKit.h>
#include <optional>

@class Browser;

@interface PlaylistEditor : NSObject <NSTextFieldDelegate>
- (instancetype)initWithBrowser:(Browser *)browser
                     playlistID:(int64_t)playlistID
                          title:(NSString *)title
                         source:(std::optional<int32_t>)source;
- (void)beginIn:(NSTableView *)table;
- (void)end;
- (void)positionIn:(NSTableView *)table row:(NSInteger)row;
@property(nonatomic, readonly) int64_t playlistID;
@property(nonatomic, readonly) std::optional<int32_t> source;
@end
