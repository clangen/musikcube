#import "Browser.h"
#include <algorithm>
#include <filesystem>
#include <mach-o/dyld.h>

namespace {
constexpr NSUInteger hexColorLength = 7;
constexpr unsigned redShift = 16, greenShift = 8, blueShift = 0;
constexpr int hexBase = 16;
constexpr CGFloat selectionTint = 0.45, backgroundTint = 0.12;
CGFloat component(unsigned rgb, unsigned shift) { return ((rgb >> shift) & UINT8_MAX) / CGFloat(UINT8_MAX); }
} // namespace
static NSMutableDictionary *colors;
static BOOL gruvbox;

NSArray<NSString *> *AppKitThemes() { return @[ @"Follow System", @"Light", @"Dark", @"Gruvbox Dark Medium" ]; }
static NSArray<NSString *> *themeNames() {
    return @[ @"", NSAppearanceNameAqua, NSAppearanceNameDarkAqua, @"gruvbox" ];
}
NSInteger AppKitThemeIndex() {
    NSString *saved = appkit::Preferences()[@"Appearance"];
    NSUInteger index = [themeNames() indexOfObject:saved ?: @""];
    return index == NSNotFound ? 0 : index;
}
void ApplyAppKitTheme(NSInteger index) {
    NSString *name = themeNames()[index];
    appkit::SetPreference(@"Appearance", name);
    /* Gruvbox uses dark AppKit controls with the WTL palette and icons. */
    gruvbox = [name isEqual:@"gruvbox"];
    [colors removeAllObjects];
    NSApp.appearance =
        name.length ? [NSAppearance appearanceNamed:gruvbox ? NSAppearanceNameDarkAqua : name] : nil;
}

static NSString *paletteName(NSAppearance *appearance) {
    if (gruvbox) {
        return @"gruvbox";
    }
    NSString *match =
        [appearance bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
    return [match isEqual:NSAppearanceNameDarkAqua] ? @"dark" : @"light";
}

static NSString *themeDirectory(NSAppearance *appearance) {
    static NSString *root = [] {
        uint32_t size = 0;
        _NSGetExecutablePath(nullptr, &size);
        std::string path(size, '\0');
        _NSGetExecutablePath(path.data(), &size);
        auto dir = std::filesystem::canonical(path.c_str()).parent_path();
        return Text(
            (dir.filename() == "MacOS" ? dir.parent_path() / "Resources/themes" : dir / "resources/wtl/themes")
                .string());
    }();
    return [root stringByAppendingPathComponent:paletteName(appearance)];
}
NSColor *AppKitTint() {
    NSArray *rgb = appkit::Preferences()[@"Tint"];
    if (rgb.count != 3) {
        return nil;
    }
    return [NSColor colorWithSRGBRed:[rgb[0] doubleValue]
                               green:[rgb[1] doubleValue]
                                blue:[rgb[2] doubleValue]
                               alpha:1];
}
void SetAppKitTint(NSColor *color) {
    NSColor *rgb = [color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (rgb) {
        appkit::SetPreference(@"Tint",
                              @[ @(rgb.redComponent), @(rgb.greenComponent), @(rgb.blueComponent) ]);
    } else {
        appkit::SetPreference(@"Tint", nil);
    }
    [colors removeAllObjects];
}
NSColor *ThemeColor(NSString *key) {
    if (!colors) {
        colors = [NSMutableDictionary dictionary];
    }
    if (colors[key]) {
        return colors[key];
    }
    NSColor *tint = AppKitTint();
    colors[key] = [NSColor colorWithName:nil
                         dynamicProvider:^NSColor *(NSAppearance *appearance) {
                             static NSMutableDictionary *palettes = [NSMutableDictionary dictionary];
                             NSString *dir = themeDirectory(appearance);
                             NSDictionary *palette = palettes[dir];
                             if (!palette) {
                                 NSData *data = [NSData
                                     dataWithContentsOfFile:[dir stringByAppendingPathComponent:@"theme.json"]];
                                 palette = data ? [NSJSONSerialization JSONObjectWithData:data
                                                                                  options:0
                                                                                    error:nil][@"colors"] : @{};
                                 palettes[dir] = palette;
                             }
                             NSString *value = palette[key];
                             if (value.length != hexColorLength) {
                                 return NSColor.windowBackgroundColor;
                             }
                             unsigned rgb = (unsigned)strtoul(value.UTF8String + 1, nullptr, hexBase);
                             NSColor *base = [NSColor colorWithSRGBRed:component(rgb, redShift)
                                                                 green:component(rgb, greenShift)
                                                                  blue:component(rgb, blueShift)
                                                                 alpha:1];
                             if (!tint || [key isEqual:@"foreground"] || [key isEqual:@"headingText"]) {
                                 return base;
                             }
                             BOOL strong = [key isEqual:@"heading"] || [key isEqual:@"categoryHeading"] ||
                                           [key isEqual:@"selection"];
                             CGFloat amount = [key isEqual:@"accent"] ? 1
                                              : strong                ? selectionTint
                                                                      : backgroundTint;
                             return [base blendedColorWithFraction:amount ofColor:tint];
                         }];
    return colors[key];
}

/* tint the material once, below all the controls in the pane. */
@interface GlassPanelTint : NSView
@property(nonatomic, copy) NSString *colorKey;
@end

@implementation GlassPanelTint
- (NSView *)hitTest:(NSPoint)point {
    return nil;
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)dirty {
    if (![paletteName(self.effectiveAppearance) isEqual:@"light"]) {
        return;
    }
    /* the popover material over mid-gray is about 75% gray in sRGB. solve
    for the tint that produces the pane color over that neutral backdrop. */
    constexpr CGFloat tintOpacity = 0.45;
    constexpr CGFloat materialGray = 0.75;
    auto channel = [](CGFloat target) {
        return std::clamp((target - materialGray * (1 - tintOpacity)) / tintOpacity, 0., 1.);
    };
    NSColor *base = [ThemeColor(self.colorKey) colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    [[NSColor colorWithSRGBRed:channel(base.redComponent)
                         green:channel(base.greenComponent)
                          blue:channel(base.blueComponent)
                         alpha:tintOpacity] setFill];
    /* AppKit can include neighboring panes in the dirty rect. */
    NSRectFillUsingOperation(self.bounds, NSCompositingOperationSourceOver);
}
@end

@interface GlassPanel : NSVisualEffectView
@end

@implementation GlassPanel
- (void)updateGlassMaterial {
    /* the sidebar material mutes almost all background color in light mode. */
    BOOL light = [paletteName(self.effectiveAppearance) isEqual:@"light"];
    self.material = light ? NSVisualEffectMaterialPopover : NSVisualEffectMaterialSidebar;
}
- (void)viewDidChangeEffectiveAppearance {
    [super viewDidChangeEffectiveAppearance];
    [self updateGlassMaterial];
}
@end

NSVisualEffectView *GlassBackdrop(NSRect frame, NSString *colorKey) {
    GlassPanel *backdrop = [[GlassPanel alloc] initWithFrame:frame];
    [backdrop updateGlassMaterial];
    backdrop.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    backdrop.state = NSVisualEffectStateActive;
    backdrop.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    GlassPanelTint *tint = [[GlassPanelTint alloc] initWithFrame:backdrop.bounds];
    tint.identifier = @"glassPanelTint";
    tint.colorKey = colorKey;
    tint.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [backdrop addSubview:tint];
    return backdrop;
}

NSColor *ListHeaderColor(ListHeader header) {
    BOOL dark = [paletteName(NSAppearance.currentDrawingAppearance) isEqual:@"dark"];
    if (header == ListHeader::Category) {
        return ThemeColor(dark ? @"categoryHeading" : @"heading");
    }
    return ThemeColor(dark ? @"listHeader" : @"surfaceAlt");
}
NSImage *ThemeIcon(NSString *name) {
    static NSMutableDictionary *icons = [NSMutableDictionary dictionary];
    if (!icons[name]) {
        icons[name] =
            [NSImage imageWithSize:NSMakeSize(appkit::iconSize, appkit::iconSize)
                           flipped:NO
                    drawingHandler:^BOOL(NSRect rect) {
                        static NSMutableDictionary *images = [NSMutableDictionary dictionary];
                        NSString *file = [themeDirectory(NSAppearance.currentDrawingAppearance)
                            stringByAppendingPathComponent:[NSString stringWithFormat:@"icons/%@.ico", name]];
                        NSImage *image = images[file];
                        if (!image) {
                            image = [[NSImage alloc] initWithContentsOfFile:file];
                            images[file] = image;
                        }
                        [image drawInRect:rect];
                        return image != nil;
                    }];
    }
    return icons[name];
}
