#import "MenuBarPlayer.h"

static constexpr NSTimeInterval spectrumInterval = 1. / 15;
namespace {
constexpr double attackSeconds = 0.033;
constexpr double decayPerSecond = 0.044 / 0.045;
constexpr double lowHz = 65, highHz = 11050;
constexpr int binCount = MC_VISUALIZER_SPECTRUM_BINS;
using SpectrumBins = std::array<float, binCount>;
constexpr int fftSize = 2 * binCount;
constexpr float noiseFloorDb = 26, displayRangeDb = 59;
constexpr NSUInteger activityLimit = 512;
constexpr NSSize activitySize = {680, 320};
constexpr CGFloat activityColumnWidth = 1100;
constexpr CGFloat uriWidth = 400;
} // namespace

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
- (int)litRows:(float)level {
    return appkit::litRows(level);
}

- (BOOL)updateFrame:(const SpectrumBins &)bins sampleRate:(uint32_t)rate {
    bool available = rate != 0;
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
        if ([self litRows:previous] != [self litRows:levels[band]]) {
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

- (BOOL)librarySpectrumVisible {
    return !hiddenToMenuBar && !dockView.hidden && [self spectrumVisible];
}

- (void)advanceSpectrum:(NSTimer *)timer {
    /* take one sample for both windows. each meter groups the same bins
    into as many bands as fit its width. */
    SpectrumBins bins {};
    uint32_t rate = 0;
    if (spectrumCapturing) {
        auto result = mc_visualizer_read_spectrum(core->Get(), bins.data(), bins.size(), &rate);
        if (result == MC_ERROR_BUSY) {
            return;
        }
        if (result != MC_OK) {
            rate = 0;
        }
    }

    BOOL libraryActive = [self librarySpectrumVisible] &&
                         [(Spectrum *)spectrumView updateFrame:bins sampleRate:rate];
    BOOL miniActive = [miniPlayer.meter updateFrame:bins sampleRate:rate];

    /* on pause both meters finish their decay before the clock stops. */
    if (!spectrumCapturing && !libraryActive && !miniActive) {
        [timer invalidate];
        spectrumTimer = nil;
    }
}

- (void)setSpectrumPlaying:(BOOL)playing {
    BOOL libraryVisible = [self librarySpectrumVisible];
    /* the panel is set up just before it appears and cleared before dismissal. */
    BOOL visible = libraryVisible || miniPlayer != nil;
    BOOL capture = playing && visible;
    if (spectrumCapturing != capture) {
        if (mc_visualizer_set_spectrum_enabled(core->Get(), capture) != MC_OK) {
            return;
        }
        spectrumCapturing = capture;
    }

    if (!libraryVisible && spectrumTimer) {
        [(Spectrum *)spectrumView clear];
    }
    if (!visible) {
        [spectrumTimer invalidate];
        spectrumTimer = nil;
        return;
    }

    if (capture && !spectrumTimer) {
        spectrumTimer = [NSTimer timerWithTimeInterval:spectrumInterval
                                               target:self
                                             selector:@selector(advanceSpectrum:)
                                             userInfo:nil
                                              repeats:YES];
        [NSRunLoop.mainRunLoop addTimer:spectrumTimer forMode:NSRunLoopCommonModes];
    }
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
