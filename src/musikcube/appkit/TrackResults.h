#import <AppKit/AppKit.h>
#include <musikcore/musikcore.hpp>

@class Browser;

@interface ListTable : NSTableView
- (NSInteger)selectionAnchor;
- (void)restoreSelection:(NSIndexSet *)selection lead:(NSInteger)lead anchor:(NSInteger)anchor;
@end

/* one displayed result keeps its source positions for queue and playlist actions. */
@interface TrackResults : NSObject
- (instancetype)initWithContext:(musik::core::api::Context &)context
                          table:(ListTable *)tracks
                         status:(NSTextField *)label
                          owner:(Browser *)browser;
- (void)clear;
- (void)search:(const musik::core::api::TrackSearch &)query
     inLibrary:(const musik::core::api::Library &)library
      reversed:(BOOL)reversed;
- (void)refreshForScan:(const musik::core::api::Library &)library order:(mc_track_search_order)order;
- (void)openPlaylist:(int64_t)playlist inLibrary:(const musik::core::api::Library &)library;
- (void)showQueue:(musik::core::api::TrackList)tracks;
- (void)sortBy:(NSSortDescriptor *)descriptor;
- (void)reapplySort:(NSSortDescriptor *)descriptor;
- (void)updateViewport;
- (void)reloadMetadataWithSort:(NSSortDescriptor *)sort includingTotals:(BOOL)totals;
- (BOOL)sourceRow:(size_t)index belongsTo:(int32_t)source;
- (NSInteger)sourceRow:(NSInteger)row;
- (std::optional<musik::core::api::Track>)trackAtRow:(NSInteger)row;
/* TrackResults owns the list until the next replacement or clear. */
@property(nonatomic, readonly) const musik::core::api::TrackList *list;
@property(nonatomic, readonly) uint64_t generation;
@property(nonatomic, readonly) size_t count;
@property(nonatomic, readonly) BOOL pending;
@property(nonatomic, readonly) BOOL refreshingForScan;
@property(nonatomic, readonly) BOOL sorting;
@property(nonatomic, readonly) BOOL reversed;
@end
