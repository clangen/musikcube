#pragma once
#import <AppKit/AppKit.h>
#include "smart-rules.h"

namespace appkit {
constexpr CGFloat ruleFieldHeight = 21;
}

/* the editor owns the draft and schema for the lifetime of this view. */
@interface SmartRuleTable : NSView
- (instancetype)initWithFrame:(NSRect)frame
                        draft:(smart::Draft &)draft
                       schema:(const smart::api::TrackPredicateQuerySchema &)schema
                      changed:(void (^)(void))changed;
- (void)reload;
- (void)markInvalid:(const smart::Rule *)rule;
@property(nonatomic) BOOL editable;
@end
