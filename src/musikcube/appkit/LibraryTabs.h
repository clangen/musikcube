#import "Browser.h"

enum class TabSelection { Background, WhenConnected, Immediate };

@interface RemoteTab : NSObject {
  @public
    NSDictionary *connection;
    LibraryView view;
    std::unique_ptr<api::RemoteSession> session;
    api::Listener listener;
    std::optional<api::Library> origin;
    BOOL connecting;
    BOOL disconnectedByUser;
    uint64_t attempt;
    NSString *failure;
}
- (NSString *)title;
- (BOOL)connected;
- (void)close;
@end

/* shared only by the tab strip controller and remote session callbacks. */
@interface Browser (LibraryTabActions)
- (void)openTab:(RemoteTab *)tab selection:(TabSelection)selection;
- (void)openConnection:(NSDictionary *)connection selection:(TabSelection)selection;
- (BOOL)disconnectTab:(RemoteTab *)tab;
- (NSMenu *)menuForRemoteTab:(RemoteTab *)tab;
- (BOOL)useLocalPlayback;
- (BOOL)selectUnavailableTab:(RemoteTab *)tab;
- (void)activateTab:(RemoteTab *)tab;
- (void)hideTab:(RemoteTab *)tab;
- (void)removeTab:(RemoteTab *)tab;
@end
