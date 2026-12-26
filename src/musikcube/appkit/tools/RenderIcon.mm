#import <AppKit/AppKit.h>
#include <initializer_list>

namespace {
NSData *renderIcon(NSString *base, NSInteger pixels) {
    /* match the macOS icon inset, rounded down to whole pixels at smaller sizes. */
    NSInteger inset = pixels * 100 / 1024;
    NSInteger side = pixels - 2 * inset;
    NSString *source = pixels <= 128 ? [base stringByAppendingFormat:@"-%ld.svg", (long)pixels]
                                     : [base stringByAppendingString:@".svg"];
    NSImageRep *svg = [NSImageRep imageRepWithContentsOfFile:source];
    if (!svg) {
        NSLog(@"Cannot load %@", source);
        return nil;
    }

    NSBitmapImageRep *bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                       pixelsWide:pixels
                                                                       pixelsHigh:pixels
                                                                    bitsPerSample:8
                                                                  samplesPerPixel:4
                                                                         hasAlpha:YES
                                                                         isPlanar:NO
                                                                   colorSpaceName:NSCalibratedRGBColorSpace
                                                                      bytesPerRow:0
                                                                     bitsPerPixel:0];
    NSGraphicsContext *context = [NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap];
    if (!context) {
        return nil;
    }

    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = context;
    CGContextClearRect(context.CGContext, CGRectMake(0, 0, pixels, pixels));
    BOOL drawn = [svg drawInRect:NSMakeRect(inset, inset, side, side)];
    [NSGraphicsContext restoreGraphicsState];
    if (!drawn) {
        return nil;
    }
    return [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
}
} // namespace

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        if (argc != 3) {
            NSLog(@"usage: appkit-icon-render source-basename output.iconset");
            return 1;
        }
        NSString *base = @(argv[1]);
        NSString *output = @(argv[2]);
        for (int points : {16, 32, 128, 256, 512}) {
            for (int scale : {1, 2}) {
                NSString *name =
                    [NSString stringWithFormat:@"icon_%dx%d%@.png", points, points, scale == 2 ? @"@2x" : @""];
                NSString *path = [output stringByAppendingPathComponent:name];
                NSData *png = renderIcon(base, points * scale);
                if (![png writeToFile:path atomically:YES]) {
                    NSLog(@"Cannot render %@", path);
                    return 1;
                }
            }
        }
    }
    return 0;
}
