#import "Browser.h"

static constexpr NSTimeInterval spectrumInterval = 1. / 15;
namespace {
constexpr double attackSeconds = 0.033;
constexpr double decayPerSecond = 0.044 / 0.045;
constexpr double lowHz = 65, highHz = 11050;
constexpr int binCount = MC_VISUALIZER_SPECTRUM_BINS;
constexpr int fftSize = 2 * binCount;
constexpr float noiseFloorDb = 26, displayRangeDb = 59;
constexpr NSUInteger activityLimit = 512;
constexpr NSSize activitySize = {680, 320};
constexpr CGFloat activityColumnWidth = 1100;
constexpr CGFloat uriWidth = 400;
} // namespace

@interface Spectrum : NSView {
    appkit::SpectrumLevels levels;
    NSInteger bands;
    NSTimeInterval lastUpdate;
}
@property(nonatomic, weak) NSTextField *caption;
- (BOOL)updateFrame:(BOOL)playing context:(const mc_context *)context;
- (void)clear;
@end
@implementation Spectrum
- (void)captionResized:(NSNotification *)notification {
    /* the duration and size arrive after the initial track count, even when the timer is idle. */
    self.needsDisplay = YES;
}
- (void)clear {
    levels.fill(0);
    lastUpdate = 0;
    self.needsDisplay = YES;
}
- (BOOL)updateFrame:(BOOL)playing context:(const mc_context *)context {
    std::array<float, MC_VISUALIZER_SPECTRUM_BINS> bins{};
    uint32_t rate = 0;
    auto result =
        playing ? mc_visualizer_read_spectrum(context, bins.data(), bins.size(), &rate) : MC_ERROR_NOT_FOUND;
    if (result == MC_ERROR_BUSY) {
        return YES;
    }
    bool available = result == MC_OK && rate;
    NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
    double elapsed = lastUpdate ? std::clamp(now - lastUpdate, 0., 1.) : spectrumInterval;
    float attack = -std::expm1(-elapsed / attackSeconds);
    float fall = elapsed * decayPerSecond;
    lastUpdate = now;
    NSInteger count = appkit::spectrumBands(NSWidth(self.bounds));
    bool changed = count != bands;
    if (count < bands) {
        std::fill(levels.begin() + count, levels.begin() + bands, 0.f);
    }
    bands = count;
    int lower = 1,
        upper = available ? std::clamp(int(highHz * fftSize / rate), int(bands + 1), binCount) : binCount;
    for (int band = 0; band < bands; ++band) {
        float peak = 0;
        if (available) {
            int next = band + 1 == bands
                           ? upper
                           : std::clamp(int(lowHz * std::pow(highHz / lowHz, double(band + 1) / bands) *
                                            fftSize / rate),
                                        lower + 1, upper - int(bands - band - 1));
            for (int i = lower; i < next; ++i) {
                peak = std::max(peak, std::clamp((bins[i] - noiseFloorDb) / displayRangeDb, 0.f, 1.f));
            }
            lower = next;
        }
        float previous = levels[band];
        levels[band] =
            peak > previous ? previous + attack * (peak - previous) : std::max(peak, previous - fall);
        if (appkit::litRows(previous) != appkit::litRows(levels[band])) {
            changed = true;
        }
    }
    if (changed) {
        self.needsDisplay = YES;
    }
    return std::any_of(levels.begin(), levels.begin() + bands, [](float level) { return level > 0; });
}
- (void)drawRect:(NSRect)dirty {
    NSTextField *caption = self.caption;
    CGFloat width = caption.stringValue.length ? NSWidth(caption.frame) : 0;
    appkit::ControlStyle::current().drawSpectrum(self.bounds, levels, PeakMeterColorsEnabled(), width);
}
@end

@interface ActivityTable : NSTableView
@end
@implementation ActivityTable
- (void)copy:(id)sender {
    if (self.numberOfSelectedRows) {
        NSMutableArray *lines = [NSMutableArray array];
        [self.selectedRowIndexes enumerateIndexesUsingBlock:^(NSUInteger row, BOOL *stop) {
            [lines addObject:[self.dataSource tableView:self
                                 objectValueForTableColumn:self.tableColumns.firstObject
                                                       row:row]];
        }];
        [NSPasteboard.generalPasteboard clearContents];
        [NSPasteboard.generalPasteboard setString:[lines componentsJoinedByString:@"\n"]
                                          forType:NSPasteboardTypeString];
    }
}
@end

@implementation Browser (Extras)
- (void)startSpectrum {
    Spectrum *meter = [Spectrum new];
    meter.caption = status;
    meter.hidden = !rows.count;
    [NSNotificationCenter.defaultCenter addObserver:meter
                                           selector:@selector(captionResized:)
                                               name:NSViewFrameDidChangeNotification
                                             object:status];
    spectrumView = meter;
    spectrumView.translatesAutoresizingMaskIntoConstraints = NO;
    [summaryPanel addSubview:spectrumView positioned:NSWindowBelow relativeTo:status];
    [NSLayoutConstraint activateConstraints:@[
        [spectrumView.leadingAnchor constraintEqualToAnchor:summaryPanel.leadingAnchor],
        [spectrumView.trailingAnchor constraintEqualToAnchor:summaryPanel.trailingAnchor],
        [spectrumView.topAnchor constraintEqualToAnchor:summaryPanel.topAnchor],
        [spectrumView.bottomAnchor constraintEqualToAnchor:summaryPanel.bottomAnchor]
    ]];
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(spectrumVisibilityChanged:)
                                               name:NSWindowDidChangeOcclusionStateNotification
                                             object:window];
}
- (BOOL)spectrumVisible {
    return window.visible && (window.occlusionState & NSWindowOcclusionStateVisible);
}
- (void)spectrumVisibilityChanged:(NSNotification *)note {
    if (!closing && playback) {
        auto state = playback->State();
        [self setSpectrumPlaying:state && state->transport_state == MC_PLAYBACK_PLAYING];
    }
}
- (void)setSpectrumPlaying:(BOOL)playing {
    Spectrum *view = (Spectrum *)spectrumView;
    BOOL visible = !dockView.hidden && [self spectrumVisible];
    BOOL capture = playing && visible;
    if (spectrumCapturing != capture) {
        if (mc_visualizer_set_spectrum_enabled(core->Get(), capture) != MC_OK) {
            return;
        }
        spectrumCapturing = capture;
    }
    /* let the bars fade on pause or stop, but discard the tail when nobody can see it. */
    if (!visible && spectrumTimer) {
        [spectrumTimer invalidate];
        spectrumTimer = nil;
        [view clear];
    }
    if (!capture || spectrumTimer) {
        return;
    }
    spectrumTimer = [NSTimer timerWithTimeInterval:spectrumInterval
                                           repeats:YES
                                             block:^(NSTimer *timer) {
                                                 BOOL active = [view updateFrame:spectrumCapturing
                                                                         context:core->Get()];
                                                 if (!spectrumCapturing && !active) {
                                                     [timer invalidate];
                                                     spectrumTimer = nil;
                                                 }
                                             }];
    [NSRunLoop.mainRunLoop addTimer:spectrumTimer forMode:NSRunLoopCommonModes];
}
- (void)record:(NSString *)line {
    BOOL follow = activityPanel.visible &&
                  (!activity.count || NSMaxY(activityTable.visibleRect) >=
                                          NSMaxY([activityTable rectOfRow:activity.count - 1]) - 1);
    BOOL trim = activity.count == activityLimit;
    if (trim) {
        [activity removeObjectAtIndex:0];
    }
    [activity addObject:line];
    if (activityPanel.visible) {
        [activityTable beginUpdates];
        if (trim) {
            [activityTable removeRowsAtIndexes:[NSIndexSet indexSetWithIndex:0]
                                 withAnimation:NSTableViewAnimationEffectNone];
        }
        [activityTable insertRowsAtIndexes:[NSIndexSet indexSetWithIndex:activity.count - 1]
                             withAnimation:NSTableViewAnimationEffectNone];
        [activityTable endUpdates];
        if (follow) {
            [activityTable scrollRowToVisible:activity.count - 1];
        }
    }
}
- (void)showActivity:(id)sender {
    if (!activityPanel) {
        activityPanel = [[NSPanel alloc]
            initWithContentRect:NSRect{NSZeroPoint, activitySize}
                      styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskResizable
                        backing:NSBackingStoreBuffered
                          defer:NO];
        activityPanel.title = @"Activity Log";
        NSScrollView *scroll = [NSScrollView new];
        scroll.hasVerticalScroller = YES;
        scroll.hasHorizontalScroller = YES;
        activityTable = [ActivityTable new];
        activityTable.allowsMultipleSelection = YES;
        NSTableColumn *column = [[NSTableColumn alloc] initWithIdentifier:@"Message"];
        column.title = @"Message";
        column.width = activityColumnWidth;
        [activityTable addTableColumn:column];
        activityTable.dataSource = self;
        scroll.documentView = activityTable;
        activityPanel.contentView = scroll;
    }
    [activityTable reloadData];
    CenterDialog(activityPanel, window, activityPanel.frame.size);
    ShowWindow(activityPanel);
    [activityPanel makeFirstResponder:activityTable];
    if (activity.count) {
        [activityTable scrollRowToVisible:activity.count - 1];
    }
}
- (void)openURI:(id)sender {
    NSAlert *dialog = [NSAlert new];
    dialog.messageText = @"Play audio file or URL";
    NSTextField *path = [[NSTextField alloc] initWithFrame:NSMakeRect(0, 0, uriWidth, appkit::fieldHeight)];
    dialog.accessoryView = path;
    [dialog addButtonWithTitle:@"Play"];
    [dialog addButtonWithTitle:@"Cancel"];
    if (uriPlayer) {
        [dialog addButtonWithTitle:@"Stop"];
    }
    dialog.window.initialFirstResponder = path;
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(dialog.window);
#endif
    [dialog beginSheetModalForWindow:window
                   completionHandler:^(NSModalResponse result) {
                       if (result == NSAlertThirdButtonReturn) {
                           [self report:uriPlayer->Stop()];
                       } else if (result == NSAlertFirstButtonReturn && path.stringValue.length) {
                           if (!uriPlayer) {
                               uriPlayer = std::make_unique<api::Player>(*core);
                           }
                           [self report:uriPlayer->Play(path.stringValue.UTF8String)];
                       }
                   }];
}
@end
