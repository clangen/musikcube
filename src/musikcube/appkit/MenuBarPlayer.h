#import "Browser.h"

/* both meters share the FFT bands, attack and decay. each view maps the
result to the number of rows it can actually draw. */
@interface Spectrum : NSView {
    appkit::SpectrumLevels levels;
    NSInteger bands;
    NSTimeInterval lastUpdate;
}

@property(nonatomic, weak) NSTextField *caption;
- (int)litRows:(float)level;
@end

@interface MenuBarPlayer : NSPanel
@property(nonatomic, readonly) Spectrum *meter;

- (instancetype)initWithOwner:(Browser *)owner;
- (void)positionAtButton:(NSStatusBarButton *)button;

- (void)displayTrack:(const api::Track *)track loading:(BOOL)loading state:(const mc_playback_state *)state;
- (void)displayCover:(CGImageRef)cover;
- (void)displayTime:(const mc_playback_state &)state;
@end
