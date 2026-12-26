#pragma once
#import <AppKit/AppKit.h>
#include <musikcore/musikcore.hpp>

@class Browser;

@interface SmartPlaylistEditor : NSWindowController
- (instancetype)initWithBrowser:(Browser *)browser
                        context:(musik::core::api::Context &)context
                        library:(const musik::core::api::Library &)library
                     generation:(uint64_t)generation
                        sources:(const std::vector<musik::core::api::SourceEntry> &)sources
                     playlistID:(int64_t)playlistID
                         source:(std::optional<int32_t>)source;
- (void)beginIn:(NSWindow *)parent;
- (void)invalidate;
@end
