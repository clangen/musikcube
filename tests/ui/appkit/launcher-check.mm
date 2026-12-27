/* exercise the chooser without asking an installed terminal to start a player. */
#import "Launcher.mm"
#include <cstdio>

static NSButton *visibleButton(NSView *view, NSString *title) {
    if (view.hidden) {
        return nil;
    }
    if ([view isKindOfClass:NSButton.class] && [((NSButton *) view).title isEqual:title]) {
        return (NSButton *) view;
    }
    for (NSView *child in view.subviews) {
        if (NSButton *button = visibleButton(child, title)) {
            return button;
        }
    }
    return nil;
}

int main() {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        [app setActivationPolicy:NSApplicationActivationPolicyProhibited];
        [app finishLaunching];
        Launcher *launcher = [Launcher new];
        [launcher startWithInterface:nil];
        NSWindow *window = nil;
        for (NSWindow *candidate in app.windows) {
            if (candidate.delegate == launcher) {
                window = candidate;
            }
        }

        NSRect frame = window.frame;
        NSString *desktop = @"Open desktop player";
        if (!window.visible || !visibleButton(window.contentView, desktop).enabled) {
            std::fprintf(stderr, "expected the player chooser\n");
            return 1;
        }

        /* a second attempt must still be cancellable after restoring the choices. */
        for (bool escape : { false, true }) {
            if (![launcher waitForPlayer:NSUUID.UUID.UUIDString]) {
                return 1;
            }
            NSButton *cancel = visibleButton(window.contentView, @"Cancel");
            if (!window.visible || !NSEqualRects(frame, window.frame) || !cancel.enabled ||
                visibleButton(window.contentView, desktop))
            {
                std::fprintf(stderr, "expected inline cancellation in the original window\n");
                return 1;
            }

            if (escape) {
                NSEvent *key = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                                location:NSZeroPoint
                                           modifierFlags:0
                                               timestamp:0
                                            windowNumber:window.windowNumber
                                                 context:nil
                                              characters:@"\e"
                             charactersIgnoringModifiers:@"\e"
                                               isARepeat:NO
                                                 keyCode:53];
                [window performKeyEquivalent:key];
            } else {
                [cancel performClick:nil];
            }
            if (!window.visible || !visibleButton(window.contentView, desktop).enabled ||
                visibleButton(window.contentView, @"Cancel"))
            {
                std::fprintf(stderr, "expected %s to restore the chooser\n", escape ? "Escape" : "Cancel");
                return 1;
            }
        }
    }
    return 0;
}
