#import "MenuBarPlayer.h"
#import <QuartzCore/QuartzCore.h>
#include <algorithm>
#include <cmath>

namespace {

/* dimensions are in points. measure up from the bottom of the panel so
adding or removing artwork never moves the timeline or the buttons. */
constexpr CGFloat panelWidth = 360;
constexpr CGFloat bodyHeight = 215;
constexpr CGFloat cornerRadius = 26;
constexpr CGFloat caretHeight = 10;
constexpr CGFloat caretHalfWidth = 18;
constexpr CGFloat panelHeight = bodyHeight + caretHeight;
constexpr CGFloat screenMargin = 4;
constexpr CGFloat menuBarGap = 3;
constexpr CGFloat panelInset = 20;
constexpr CGFloat centerX = panelWidth / 2;

constexpr NSTimeInterval artworkFadeDuration = 0.75;
constexpr float artworkFrameRate = 60;

constexpr CGFloat coverSize = 90;
constexpr CGFloat coverGap = 15;
constexpr CGFloat coverRadius = 13;
constexpr CGFloat headerInset = 18;
constexpr CGFloat headerY = bodyHeight - coverSize - headerInset;
constexpr CGFloat headerCenter = headerY + coverSize / 2;
constexpr CGFloat openSize = 33;
constexpr CGFloat openIconSize = 14;
constexpr CGFloat openX = panelWidth - panelInset - openSize;
constexpr CGFloat textGap = 12;
constexpr CGFloat textEnd = openX - textGap;

constexpr CGFloat modeIconSize = 15;
constexpr CGFloat playIconSize = 20;

/* match the Windows tray meter. the bottom third stays clear for the
transport controls. round the pitch once so every row has the same height. */
constexpr int meterRows = 15;
constexpr CGFloat meterDepth = 2. / 3.;
constexpr CGFloat meterTopInset = 10;
constexpr CGFloat gap = 2;
const CGFloat meterBottom = std::round(bodyHeight * (1 - meterDepth));
const CGFloat rowPitch = std::round((bodyHeight - meterBottom - meterTopInset) / meterRows);
const CGFloat cellHeight = rowPitch - gap;
const CGFloat meterHeight = meterRows * rowPitch - gap;

/* the first three colors run up the meter. the remaining colors include
the opacity of each gradient so the glass can fade to the no-art theme. */
enum PaletteIndex { paletteShadow, paletteMidtone, paletteHighlight, paletteWash, paletteEdge, paletteGlow };

NSRect centeredSquare(CGFloat x, CGFloat y, CGFloat size) {
    return NSMakeRect(x - size / 2, std::floor(y - size / 2), size, size);
}

NSColor *rgb(unsigned color) {
    return [NSColor colorWithSRGBRed:((color >> 16) & 255) / 255.
                               green:((color >> 8) & 255) / 255.
                                blue:(color & 255) / 255.
                               alpha:1];
}

/* sample once per cover. favor colorful pixels within each brightness range
so a white border or a black background doesn't wash out the meter. */
NSArray<NSColor *> *meterColors(CGImageRef cover) {
    static NSArray *fallback = @[ rgb(0x68f4e1), rgb(0x94b8ff), rgb(0xe4bcff) ];
    if (!cover) {
        return fallback;
    }

    /* a small bitmap keeps the cost of choosing colors independent of the
    original resolution. ignore transparent padding around the cover. */
    constexpr int side = 24;
    constexpr int minimumAlpha = 128;

    struct Pixel {
        uint8_t r, g, b, a;

        /* approximate perceived brightness. green contributes more than blue. */
        int Brightness() const { return (this->r * 3 + this->g * 6 + this->b) / 10; }

        int Chroma() const {
            return std::max({this->r, this->g, this->b}) - std::min({this->r, this->g, this->b});
        }
    };

    std::array<Pixel, side * side> pixels{};
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef context = CGBitmapContextCreate(pixels.data(), side, side, 8, side * sizeof(Pixel), space,
                                                 kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);

    if (!context) {
        return fallback;
    }

    CGContextSetInterpolationQuality(context, kCGInterpolationMedium);
    CGContextDrawImage(context, CGRectMake(0, 0, side, side), cover);
    CGContextRelease(context);

    auto end = std::remove_if(pixels.begin(), pixels.end(), [](Pixel p) { return p.a < minimumAlpha; });
    auto count = end - pixels.begin();
    if (!count) {
        return fallback;
    }

    /* pick the most colorful sample near each percentile. raise the value
    of dark samples without turning their reds and blues into pastels. */
    std::sort(pixels.begin(), end, [](Pixel a, Pixel b) { return a.Brightness() < b.Brightness(); });

    auto sample = [&](double percentile, CGFloat minimumValue) {
        constexpr double sampleRadius = .1;
        auto start = pixels.begin() + int((percentile - sampleRadius) * count);
        auto stop = pixels.begin() + int(std::ceil((percentile + sampleRadius) * count));
        Pixel p = *std::max_element(start, stop, [](Pixel a, Pixel b) { return a.Chroma() < b.Chroma(); });
        NSColor *base = [NSColor colorWithSRGBRed:p.r / 255. green:p.g / 255. blue:p.b / 255. alpha:1];

        return [NSColor colorWithHue:base.hueComponent
                          saturation:base.saturationComponent
                          brightness:std::max(minimumValue, base.brightnessComponent)
                               alpha:1];
    };

    return @[ sample(.37, .84), sample(.65, .93), sample(.90, 1) ];
}

NSArray<NSColor *> *palette(CGImageRef cover) {
    NSArray<NSColor *> *bars = meterColors(cover);
    NSColor *edge = bars[cover ? paletteShadow : paletteHighlight];
    NSColor *glow = bars[cover ? paletteHighlight : paletteShadow];

    return [bars arrayByAddingObjectsFromArray:@[
        [bars[paletteMidtone] colorWithAlphaComponent:cover ? .48 : .18],
        [edge colorWithAlphaComponent:.22],
        [glow colorWithAlphaComponent:.33],
    ]];
}

NSArray<NSColor *> *blendColors(NSArray<NSColor *> *from, NSArray<NSColor *> *to, CGFloat progress) {
    if (progress >= 1) {
        return to;
    }

    /* AppKit's default blend converts through calibrated RGB, which
    can shift saturated artwork colors even at the ends of the fade. */
    auto mix = [progress](CGFloat a, CGFloat b) { return a + (b - a) * progress; };
    NSMutableArray *colors = [NSMutableArray arrayWithCapacity:to.count];

    for (NSUInteger i = 0; i < to.count; ++i) {
        NSColor *a = [from[i] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        NSColor *b = [to[i] colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
        [colors addObject:[NSColor colorWithSRGBRed:mix(a.redComponent, b.redComponent)
                                              green:mix(a.greenComponent, b.greenComponent)
                                               blue:mix(a.blueComponent, b.blueComponent)
                                              alpha:mix(a.alphaComponent, b.alphaComponent)]];
    }
    return colors;
}

void drawCover(NSImage *image, NSRect bounds, CGFloat opacity) {
    if (!image || opacity <= 0) {
        return;
    }

    /* match the image view's aspect fit, including rectangular covers. */
    NSSize size = image.size;
    CGFloat scale = std::min(NSWidth(bounds) / size.width, NSHeight(bounds) / size.height);
    CGFloat width = size.width * scale;
    CGFloat height = size.height * scale;
    NSRect rect = NSMakeRect(NSMidX(bounds) - width / 2, NSMidY(bounds) - height / 2, width, height);
    [image drawInRect:rect fromRect:NSZeroRect operation:NSCompositingOperationPlusLighter fraction:opacity];
}

NSImage *blendCovers(NSImage *from, NSImage *to, CGFloat progress) {
    if (progress <= 0) {
        return from;
    }
    if (progress >= 1) {
        return to;
    }

    /* add the weighted images on a transparent backing so the glass never
    shows through halfway between two opaque covers. */
    return [NSImage imageWithSize:NSMakeSize(coverSize, coverSize)
                          flipped:NO
                   drawingHandler:^BOOL(NSRect bounds) {
                       drawCover(from, bounds, 1 - progress);
                       drawCover(to, bounds, progress);
                       return YES;
                   }];
}

/* the caret and body share a single clip and rim. slide the tip along the
top edge if the screen edge prevents centering the panel under the icon. */
void shapePanel(NSView *view, CGFloat tip) {
    constexpr CGFloat radius = cornerRadius, top = bodyHeight, apex = panelHeight - .5;
    constexpr CGFloat shoulder = 8, crown = 6;

    CGMutablePathRef path = CGPathCreateMutable();
    CGPathMoveToPoint(path, nullptr, radius, top);
    CGPathAddLineToPoint(path, nullptr, tip - caretHalfWidth, top);
    CGPathAddCurveToPoint(path, nullptr, tip - shoulder, top, tip - crown, apex, tip, apex);
    CGPathAddCurveToPoint(path, nullptr, tip + crown, apex, tip + shoulder, top, tip + caretHalfWidth, top);

    CGPathAddArcToPoint(path, nullptr, panelWidth, top, panelWidth, 0, radius);
    CGPathAddArcToPoint(path, nullptr, panelWidth, 0, 0, 0, radius);
    CGPathAddArcToPoint(path, nullptr, 0, 0, 0, top, radius);
    CGPathAddArcToPoint(path, nullptr, 0, top, radius, top, radius);
    CGPathCloseSubpath(path);

    CAShapeLayer *mask = [CAShapeLayer layer];
    mask.path = path;
    view.layer.mask = mask;

    CAShapeLayer *rim = [CAShapeLayer layer];
    rim.path = path;
    rim.lineWidth = 1.5;
    rim.fillColor = nil;
    rim.strokeColor = [NSColor.whiteColor colorWithAlphaComponent:.37].CGColor;
    rim.zPosition = 1;
    [view.layer addSublayer:rim];
    CGPathRelease(path);
}

NSImage *symbol(NSString *name, CGFloat size) {
    auto config = [NSImageSymbolConfiguration configurationWithPointSize:size weight:NSFontWeightSemibold];
    return [[NSImage imageWithSystemSymbolName:name
                      accessibilityDescription:nil] imageWithSymbolConfiguration:config];
}
} // namespace

@interface MenuBarSpectrum : Spectrum
@property(nonatomic, copy) NSArray<NSColor *> *colors;
@end

@implementation MenuBarSpectrum

- (int)litRows:(float)level {
    return std::clamp(int(std::ceil(level * meterRows)), 0, meterRows);
}

/* let clicks through to the controls in front of the meter. */
- (NSView *)hitTest:(NSPoint)point {
    return nil;
}

- (void)drawRect:(NSRect)dirty {
    /* whole cells on a fixed pitch keep the gaps equal at both backing scales.
    fade below the metadata so the timeline and transport stay legible. */
    constexpr CGFloat peakCenter = panelWidth * .69, peakSpread = panelWidth * .17;
    constexpr CGFloat fullStrength = .78, fadeExponent = 2;
    constexpr CGFloat tintStart = .52, tintSpan = .5;
    constexpr CGFloat onAlpha = .83, offAlpha = .08, edgeAlpha = .15;

    NSInteger count = appkit::spectrumBands(NSWidth(self.bounds));
    CGFloat pitch = panelWidth / count;

    /* the title sits on the left. let the peaks shine through most strongly
    in the space between the text and the open button. */
    std::array<int, appkit::maxSpectrumBands> lit{};
    std::array<CGFloat, appkit::maxSpectrumBands> strength{};
    for (NSInteger band = 0; band < count; ++band) {
        lit[band] = [self litRows:levels[band]];
        CGFloat distance = (band * pitch - peakCenter) / peakSpread;
        strength[band] = edgeAlpha + (1 - edgeAlpha) * std::exp(-distance * distance);
    }

    CGContextRef context = NSGraphicsContext.currentContext.CGContext;
    CGContextSaveGState(context);

    /* one color per row. only opacity changes from one cell to the next. */
    for (int row = 0; row < meterRows; ++row) {
        CGFloat height = row / CGFloat(meterRows - 1);
        CGFloat blend = std::clamp((height - tintStart) / tintSpan, 0., 1.) * paletteHighlight;
        NSInteger index = std::min<NSInteger>(paletteMidtone, NSInteger(blend));
        NSColor *color = [self.colors[index] blendedColorWithFraction:blend - index
                                                              ofColor:self.colors[index + 1]];
        [color setFill];

        CGFloat fade = std::min(1., std::pow(height / fullStrength, fadeExponent));

        for (NSInteger band = 0; band < count; ++band) {
            CGFloat x = gap / 2 + band * pitch;
            CGFloat intensity = row < lit[band] ? onAlpha : offAlpha;
            CGContextSetAlpha(context, intensity * fade * strength[band]);
            CGContextFillRect(context, CGRectMake(x, row * rowPitch, pitch - gap, cellHeight));
        }
    }

    CGContextRestoreGState(context);
}
@end

@interface MenuBarSurface : NSView
@property(nonatomic, copy) NSArray<NSColor *> *colors;
@end

@implementation MenuBarSurface

/* keep the album tint on a separate view. a changing spectrum does not
need to repaint the gradients or sample the artwork again. */
- (void)drawRect:(NSRect)dirty {
    BOOL solid =
        !AppKitLiquidGlass() || NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceTransparency;
    [[rgb(0x101930) colorWithAlphaComponent:solid ? 1 : .74] setFill];
    NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);

    NSColor *low = [rgb(0x3973ae) colorWithAlphaComponent:.16];
    NSGradient *wash = [[NSGradient alloc] initWithColors:@[
        self.colors[paletteWash], self.colors[paletteEdge], low, [low colorWithAlphaComponent:.03]
    ]];
    [wash drawInRect:self.bounds angle:-90];

    /* concentrate the brightest part of the wash around the sleeve. */
    NSGradient *light =
        [[NSGradient alloc] initWithStartingColor:self.colors[paletteGlow]
                                      endingColor:[self.colors[paletteMidtone] colorWithAlphaComponent:0]];
    NSPoint center = NSMakePoint(panelInset + coverSize / 2, bodyHeight);
    [light drawFromCenter:center radius:0 toCenter:center radius:panelWidth * .45 options:0];
}
@end

/* drive the cover, header and palette with one eased value. the spectrum
continues to draw live levels even during a long color transition. */
@interface ArtworkFade : NSAnimation
@property(nonatomic, copy) void (^drawFrame)(CGFloat);
@end

@implementation ArtworkFade

- (void)setCurrentProgress:(NSAnimationProgress)progress {
    [super setCurrentProgress:progress];
    if (self.drawFrame) {
        self.drawFrame(self.currentValue);
    }
}

@end

@implementation MenuBarPlayer {
    MenuBarSurface *surface;
    NSImageView *coverView;
    ArtworkFade *artworkFade;
    NSTextField *song, *artist, *album, *elapsed, *duration;
    NSSlider *seek;
    NSButton *play, *shuffle, *repeat;
    NSArray<NSButton *> *buttons;
}

- (BOOL)canBecomeKeyWindow {
    return YES;
}

- (void)cancelOperation:(id)sender {
    [(Browser *)self.delegate dismissMiniPlayer];
}

- (instancetype)initWithOwner:(Browser *)owner {
    NSRect frame = NSMakeRect(0, 0, panelWidth, panelHeight);
    self = [super initWithContentRect:frame
                            styleMask:NSWindowStyleMaskBorderless
                              backing:NSBackingStoreBuffered
                                defer:NO];
    if (!self) {
        return nil;
    }

    /* only the custom outline is visible. the transparent corners belong
    to the window so AppKit can cast a single shadow around the caret. */
    self.opaque = NO;
    self.animationBehavior = NSWindowAnimationBehaviorNone;
    self.backgroundColor = NSColor.clearColor;
    self.hasShadow = YES;
    self.hidesOnDeactivate = NO;
    self.releasedWhenClosed = NO;
    self.level = NSStatusWindowLevel;
    self.collectionBehavior =
        NSWindowCollectionBehaviorMoveToActiveSpace | NSWindowCollectionBehaviorFullScreenAuxiliary;
    self.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
    self.title = @"musikcube mini-player";
    self.delegate = owner;
    self.contentView.wantsLayer = YES;

    [self buildSurface:frame];
    [self buildMetadata];
    [self buildTimeline:owner];
    [self buildControls:owner];
    return self;
}

- (void)buildSurface:(NSRect)frame {
    surface = [[MenuBarSurface alloc] initWithFrame:frame];

    /* the same surface draws an opaque background on older systems or
    when the user has turned off glass. */
#ifdef __MAC_26_0
    if (@available(macOS 26.0, *)) {
        if (AppKitLiquidGlass()) {
            NSGlassEffectView *glass = [[NSGlassEffectView alloc] initWithFrame:frame];
            glass.cornerRadius = 0;
            glass.contentView = surface;
            [self.contentView addSubview:glass];
        }
    }
#endif

    if (!surface.superview) {
        [self.contentView addSubview:surface];
    }

    _meter = [[MenuBarSpectrum alloc] initWithFrame:NSMakeRect(0, meterBottom, panelWidth, meterHeight)];
    [surface addSubview:_meter];
}

- (NSTextField *)labelIn:(NSRect)rect font:(NSFont *)font opacity:(CGFloat)opacity {
    NSTextField *field = [NSTextField labelWithString:@""];
    field.frame = rect;
    field.font = font;
    field.textColor = [NSColor.whiteColor colorWithAlphaComponent:opacity];
    field.lineBreakMode = NSLineBreakByTruncatingTail;
    field.maximumNumberOfLines = 1;
    [surface addSubview:field];
    return field;
}

- (void)buildMetadata {
    coverView = [[NSImageView alloc] initWithFrame:NSMakeRect(panelInset, headerY, coverSize, coverSize)];
    coverView.identifier = @"miniCover";
    coverView.imageScaling = NSImageScaleProportionallyUpOrDown;
    coverView.wantsLayer = YES;
    coverView.layer.cornerRadius = coverRadius;
    coverView.layer.masksToBounds = YES;
    [surface addSubview:coverView];

    constexpr CGFloat titleSize = 18, artistSize = 14, albumSize = 13;
    constexpr CGFloat titleHeight = 24, artistHeight = 20, albumHeight = 19;
    constexpr CGFloat creditSpacing = 1, titleSpacing = 3;
    constexpr CGFloat blockHeight = titleHeight + titleSpacing + artistHeight + creditSpacing + albumHeight;
    constexpr CGFloat albumY = headerY + (coverSize - blockHeight) / 2;
    constexpr CGFloat artistY = albumY + albumHeight + creditSpacing;
    constexpr CGFloat titleY = artistY + artistHeight + titleSpacing;
    constexpr CGFloat textWidth = textEnd - panelInset;

    song = [self labelIn:NSMakeRect(panelInset, titleY, textWidth, titleHeight)
                    font:[NSFont systemFontOfSize:titleSize weight:NSFontWeightSemibold]
                 opacity:1];
    song.identifier = @"miniTitle";

    artist = [self labelIn:NSMakeRect(panelInset, artistY, textWidth, artistHeight)
                      font:[NSFont systemFontOfSize:artistSize weight:NSFontWeightMedium]
                   opacity:1];

    album = [self labelIn:NSMakeRect(panelInset, albumY, textWidth, albumHeight)
                     font:[NSFont systemFontOfSize:albumSize]
                  opacity:.8];
}

/* reserve the larger time on both sides. monospaced digits keep the thumb
still as the elapsed time gains a digit during a long track. */
- (void)layoutTimeline {
    constexpr CGFloat timelineY = 84;
    constexpr CGFloat minimumTimeWidth = 46;
    constexpr CGFloat timeInset = 12;
    constexpr CGFloat seekHeight = 22;
    constexpr CGFloat sliderPadding = 4;

    /* these frames include the insets on both sides of the text. */
    NSSize left = elapsed.cell.cellSize;
    NSSize right = duration.cell.cellSize;
    CGFloat width = ceil(std::max({minimumTimeWidth, left.width, right.width}));
    if (NSWidth(elapsed.frame) == width || seek.cell.highlighted) {
        return;
    }

    CGFloat height = ceil(std::max(left.height, right.height));
    CGFloat y = floor(timelineY - height / 2);
    elapsed.frame = NSMakeRect(timeInset, y, width, height);
    duration.frame = NSMakeRect(panelWidth - timeInset - width, y, width, height);

    CGFloat inset = timeInset + width - sliderPadding;
    seek.frame = NSMakeRect(inset, timelineY - seekHeight / 2, panelWidth - 2 * inset, seekHeight);
}

- (void)buildTimeline:(Browser *)owner {
    constexpr CGFloat timeSize = 11;
    NSFont *digits = [NSFont monospacedDigitSystemFontOfSize:timeSize weight:NSFontWeightMedium];
    elapsed = [self labelIn:NSZeroRect font:digits opacity:.9];
    duration = [self labelIn:NSZeroRect font:digits opacity:.9];
    elapsed.identifier = @"miniElapsed";
    duration.identifier = @"miniDuration";
    elapsed.alignment = duration.alignment = NSTextAlignmentCenter;
    elapsed.stringValue = duration.stringValue = @"—";

    seek = [NSSlider sliderWithValue:0 minValue:0 maxValue:1 target:owner action:@selector(seek:)];
    seek.identifier = @"miniSeek";
    seek.controlSize = NSControlSizeSmall;
    seek.continuous = NO;
    seek.trackFillColor = rgb(0xb1d5ff);
    [seek setAccessibilityLabel:@"Playback position"];
    [surface addSubview:seek];
    [self layoutTimeline];
}

- (void)buildControls:(Browser *)owner {
    constexpr CGFloat controlsY = 41;
    constexpr CGFloat controlSize = 40;
    constexpr CGFloat playSize = 46;
    constexpr CGFloat modeOffset = 142;
    constexpr CGFloat skipOffset = 72;
    constexpr CGFloat skipIconSize = 18;

    /* send the same tagged commands as the full player, including its
    handling of paused tracks and the current remote library. */
    auto button = [&](NSString *name, NSString *title, CGFloat x, CGFloat size, mc_playback_command command) {
        NSButton *control = [NSButton buttonWithImage:symbol(name, size)
                                               target:owner
                                               action:@selector(command:)];
        control.frame = centeredSquare(x, controlsY, controlSize);
        control.bordered = NO;
        control.contentTintColor = NSColor.whiteColor;
        control.toolTip = title;
        [control setAccessibilityLabel:title];
        control.tag = command;
        [surface addSubview:control];
        return control;
    };

    shuffle = button(@"shuffle", @"Shuffle", centerX - modeOffset, modeIconSize, MC_PLAYBACK_TOGGLE_SHUFFLE);
    NSButton *previous =
        button(@"backward.fill", @"Previous", centerX - skipOffset, skipIconSize, MC_PLAYBACK_PREVIOUS);

    play = button(@"play.fill", @"Play", centerX, playIconSize, MC_PLAYBACK_TOGGLE_PAUSE);
    play.identifier = @"miniPlay";
    play.frame = centeredSquare(centerX, controlsY, playSize);
    play.wantsLayer = YES;
    play.layer.backgroundColor = NSColor.whiteColor.CGColor;
    play.layer.cornerRadius = playSize / 2;
    play.contentTintColor = rgb(0x19223a);

    NSButton *next = button(@"forward.fill", @"Next", centerX + skipOffset, skipIconSize, MC_PLAYBACK_NEXT);
    repeat = button(@"repeat", @"Repeat", centerX + modeOffset, modeIconSize, MC_PLAYBACK_TOGGLE_REPEAT);
    buttons = @[ shuffle, previous, play, next, repeat ];

    /* restoring the library must work even when playback is unavailable. */
    NSButton *open = [NSButton buttonWithImage:symbol(@"chevron.right", openIconSize)
                                        target:owner
                                        action:@selector(restorePlayer:)];
    open.identifier = @"openFullPlayer";
    open.bordered = NO;
    open.frame = centeredSquare(openX + openSize / 2, headerCenter, openSize);
    open.wantsLayer = YES;
    open.layer.cornerRadius = openSize / 2;
    open.layer.backgroundColor = [NSColor.whiteColor colorWithAlphaComponent:.13].CGColor;
    open.layer.borderColor = [NSColor.whiteColor colorWithAlphaComponent:.3].CGColor;
    open.layer.borderWidth = .75;
    open.contentTintColor = NSColor.whiteColor;
    open.toolTip = @"Show musikcube";
    [open setAccessibilityLabel:open.toolTip];
    [surface addSubview:open];
}

- (void)positionAtButton:(NSStatusBarButton *)button {
    NSRect anchor = [button.window convertRectToScreen:[button convertRect:button.bounds toView:nil]];
    NSScreen *display = button.window.screen ?: NSScreen.mainScreen;
    NSRect screen = display.frame;

    CGFloat mid = NSMidX(anchor);
    CGFloat x = std::clamp(round(mid - centerX), NSMinX(screen) + screenMargin,
                           NSMaxX(screen) - panelWidth - screenMargin);

    constexpr CGFloat tipInset = cornerRadius + caretHalfWidth;
    shapePanel(self.contentView, std::clamp(mid - x, tipInset, panelWidth - tipInset));

    CGFloat bottom = std::min(NSMinY(anchor), NSMinY(button.window.frame));
    [self setFrameTopLeftPoint:NSMakePoint(x, bottom - menuBarGap)];
}

- (void)applyPalette:(NSArray<NSColor *> *)colors textOrigin:(CGFloat)x {
    surface.colors = colors;
    ((MenuBarSpectrum *)self.meter).colors = colors;
    surface.needsDisplay = self.meter.needsDisplay = YES;

    /* the text only moves when one of the two songs has no artwork. */
    if (x == NSMinX(song.frame)) {
        return;
    }

    /* keep the sleeve inside the space to the left of the title while
    the header expands or contracts. */
    CGFloat size = coverSize * (x - panelInset) / (coverSize + coverGap);
    coverView.frame = NSMakeRect(panelInset, headerCenter - size / 2, size, size);

    for (NSTextField *field in @[ song, artist, album ]) {
        NSRect frame = field.frame;
        frame.origin.x = x;
        frame.size.width = textEnd - x;
        field.frame = frame;
    }
}

- (void)dealloc {
    [artworkFade stopAnimation];
}

- (void)displayCover:(CGImageRef)cover {
    BOOL animate = self.visible && AnimateWindow(self);
    [[self transitionToCover:cover animated:animate] startAnimation];
}

- (NSAnimation *)transitionToCover:(CGImageRef)cover animated:(BOOL)animate {
    BOOL interrupted = artworkFade != nil;
    [artworkFade stopAnimation];
    artworkFade = nil;

    NSArray<NSColor *> *colors = palette(cover);
    NSImage *image = cover ? [[NSImage alloc] initWithCGImage:cover size:NSZeroSize] : nil;
    CGFloat textX = panelInset + (cover ? coverSize + coverGap : 0);

    if (!surface.colors || !animate || (!image && coverView.hidden)) {
        coverView.image = image;
        coverView.hidden = !image;
        [self applyPalette:colors textOrigin:textX];
        return nil;
    }

    /* if another song starts mid-fade, continue from the visible colors
    and cover instead of jumping to the previous song's destination. */
    NSArray<NSColor *> *startColors = surface.colors;
    CGFloat startX = NSMinX(song.frame);
    NSImage *startImage = coverView.image;
    if (interrupted && startImage && !NSIsEmptyRect(coverView.bounds)) {
        /* flatten only interrupted blends. otherwise a run of fast skips
        would keep every earlier cover and drawing block alive. */
        NSBitmapImageRep *snapshot = [coverView bitmapImageRepForCachingDisplayInRect:coverView.bounds];
        [coverView cacheDisplayInRect:coverView.bounds toBitmapImageRep:snapshot];
        startImage = [[NSImage alloc] initWithCGImage:snapshot.CGImage size:coverView.bounds.size];
    }
    coverView.hidden = NO;

    artworkFade = [[ArtworkFade alloc] initWithDuration:artworkFadeDuration
                                         animationCurve:NSAnimationEaseInOut];
    artworkFade.animationBlockingMode = NSAnimationNonblocking;
    artworkFade.frameRate = artworkFrameRate;

    __weak MenuBarPlayer *weakPlayer = self;
    artworkFade.drawFrame = ^(CGFloat progress) {
        MenuBarPlayer *player = weakPlayer;
        if (!player) {
            return;
        }

        [player applyPalette:blendColors(startColors, colors, progress)
                  textOrigin:startX + (textX - startX) * progress];
        player->coverView.image = blendCovers(startImage, image, progress);
        if (progress >= 1) {
            player->coverView.hidden = !image;
            player->artworkFade = nil;
        }
    };
    return artworkFade;
}

- (void)displayTrack:(const api::Track *)track loading:(BOOL)loading state:(const mc_playback_state *)state {
    song.stringValue = track ? Text(track->Title()) : (loading ? @"Loading…" : @"Nothing playing");
    artist.stringValue = track ? Text(track->Artist()) : @"";
    album.stringValue = track ? Text(track->Album()) : @"";
    for (NSTextField *field in @[ song, artist, album ]) {
        field.toolTip = field.stringValue;
    }

    for (NSButton *control in buttons) {
        control.enabled = state != nullptr;
    }

    BOOL playing = state && state->transport_state == MC_PLAYBACK_PLAYING;
    play.image = symbol(playing ? @"pause.fill" : @"play.fill", playIconSize);
    play.toolTip = playing ? @"Pause" : @"Play";
    [play setAccessibilityLabel:play.toolTip];

    NSColor *active = rgb(0x96c9ff);
    shuffle.contentTintColor = state && state->shuffled ? active : NSColor.whiteColor;
    repeat.contentTintColor = state && state->repeat != MC_PLAYBACK_REPEAT_OFF ? active : NSColor.whiteColor;
    repeat.image =
        symbol(state && state->repeat == MC_PLAYBACK_REPEAT_TRACK ? @"repeat.1" : @"repeat", modeIconSize);

    if (!state) {
        seek.enabled = NO;
        seek.doubleValue = 0;
        elapsed.stringValue = duration.stringValue = @"—";
        [self layoutTimeline];
    }
}

- (void)displayTime:(const mc_playback_state &)state {
    seek.enabled = state.duration > 0;
    seek.maxValue = std::max(1., state.duration);

    /* don't move the thumb out from under a drag when the clock ticks. */
    if (!seek.cell.highlighted) {
        seek.doubleValue = state.position;
        elapsed.stringValue = Time(state.position);
    }

    duration.stringValue = seek.enabled ? Time(state.duration) : @"—";
    [self layoutTimeline];
}
@end
