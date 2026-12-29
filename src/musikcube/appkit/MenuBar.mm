#import "MenuBarPlayer.h"
#import <QuartzCore/QuartzCore.h>

namespace {

constexpr NSTimeInterval revealDuration = .20;
constexpr NSTimeInterval dismissDuration = .13;
constexpr CGFloat panelTravel = 10;

bool animatePlayers() {
    return NSApp.activationPolicy == NSApplicationActivationPolicyRegular &&
           !NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
}

void hidePlayerWindow(NSWindow *player) {
    if (!animatePlayers() || !player.visible) {
        [player orderOut:nil];
        return;
    }

    /* stop accepting clicks immediately. a fading panel can still cover
    the controls of the window the user just opened. */
    player.ignoresMouseEvents = YES;

    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext *context) {
            context.duration = dismissDuration;
            context.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseIn];
            [player.animator setAlphaValue:0];

            if ([player isKindOfClass:MenuBarPlayer.class]) {
                [player.animator setFrame:NSOffsetRect(player.frame, 0, panelTravel) display:YES];
            }
        }
        completionHandler:^{
            /* reopening the library during the fade restores input. don't let
            the old completion hide the newly active window. */
            if (player.ignoresMouseEvents) {
                [player orderOut:nil];
            }
        }];
}

NSImage *menuBarIcon() {
    /* just the foreground path from musikcube-crt-16.svg. keep it available
    in the command-line player as well as the app bundle. */
    NSString *mark = @"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 14 14' width='21' height='21'>"
                      "<path d='M2 4.5 5.5 6.5V7.5L2 9.5V8L4 7 2 6Z M7 4 12 2.5V8C12 9.4 9 9.6 9 8.2"
                      "Q9 7 11 7V4.5L8 5.3V10 C8 11.5 5 11.6 5 10.2Q5 9 7 9Z'/></svg>";
    NSImage *image = [[NSImage alloc] initWithData:[mark dataUsingEncoding:NSUTF8StringEncoding]];
    [image setTemplate:YES];
    return image;
}
} // namespace

void ShowPlayerWindow(NSWindow *player) {
    player.ignoresMouseEvents = NO;
    if (!animatePlayers()) {
        player.alphaValue = 1;
        ShowWindow(player);
        return;
    }

    /* the mini-player drops from the icon. keep the library at its saved
    frame, even if the user reverses a fade or quits midway through it. */
    NSRect destination = player.frame;
    BOOL panel = [player isKindOfClass:MenuBarPlayer.class];
    if (!player.visible) {
        player.alphaValue = 0;
        if (panel) {
            [player setFrame:NSOffsetRect(destination, 0, panelTravel) display:NO];
        }
    }

    ShowWindow(player);

    [NSAnimationContext
        runAnimationGroup:^(NSAnimationContext *context) {
            context.duration = revealDuration;
            context.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
            [player.animator setAlphaValue:1];

            if (panel) {
                [player.animator setFrame:destination display:YES];
            }
        }
        completionHandler:nil];
}

@implementation Browser (MenuBar)

/* the preference owns the icon. either player can be open on its own,
and the mini-player can also sit above the library. */
- (void)setMenuBarEnabled:(BOOL)enabled {
    if (!enabled) {
        [self dismissMiniPlayer];

        /* turning off the setting must leave a way to reach the library. */
        if (hiddenToMenuBar && !closing) {
            [self restorePlayer:nil];
        }

        if (menuBarItem) {
            [NSStatusBar.systemStatusBar removeStatusItem:menuBarItem];
            menuBarItem = nil;
        }
        return;
    }

    if (menuBarItem) {
        return;
    }

    NSStatusBar *bar = NSStatusBar.systemStatusBar;
    NSStatusItem *item = [bar statusItemWithLength:NSSquareStatusItemLength];
    NSStatusBarButton *button = item.button;
    NSImage *icon = menuBarIcon();
    if (!button || !icon) {
        if (item) {
            [bar removeStatusItem:item];
        }
        [self presentError:@"Could not add musikcube to the menu bar."];
        return;
    }

    button.image = icon;
    button.toolTip = @"musikcube";
    [button setAccessibilityLabel:@"musikcube"];
    button.target = self;
    button.action = @selector(menuBarClicked:);

    /* assigning a permanent menu would consume ordinary clicks too. */
    [button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];

    menuBarItem = item;
}

- (BOOL)windowShouldClose:(NSWindow *)sender {
    if (sender != window || closing || !core || !menuBarItem) {
        return YES;
    }

    /* the window stays visible until the fade ends. remember the user's
    intent immediately so a Dock click can reverse the transition. */
    hiddenToMenuBar = YES;

    /* closing a floating pane would dock it again. keep its layout intact. */
    for (NSPanel *panel in floating.allValues) {
        [panel orderOut:nil];
    }

    [settingsPanel orderOut:nil];
    [activityPanel orderOut:nil];
    hidePlayerWindow(window);

    [self setSpectrumPlaying:spectrumCapturing];

    /* cancel the close so AppKit keeps this window, its selection and its queue. */
    return NO;
}

- (NSMenu *)menuBarCommands {
    NSMenu *menu = [NSMenu new];
    NSMenuItem *open = [menu addItemWithTitle:@"Show musikcube"
                                       action:@selector(restorePlayer:)
                                keyEquivalent:@""];
    open.target = self;

    [menu addItem:NSMenuItem.separatorItem];

    NSMenuItem *quit = [menu addItemWithTitle:@"Quit" action:@selector(terminate:) keyEquivalent:@"q"];
    quit.target = NSApp;

    return menu;
}

- (void)menuBarClicked:(NSStatusBarButton *)button {
    NSEvent *event = NSApp.currentEvent;
    if (event.type == NSEventTypeRightMouseUp || (event.modifierFlags & NSEventModifierFlagControl)) {
        [self dismissMiniPlayer];
        CGFloat bottom = button.flipped ? NSMaxY(button.bounds) : NSMinY(button.bounds);
        [[self menuBarCommands] popUpMenuPositioningItem:nil atLocation:NSMakePoint(0, bottom) inView:button];
        return;
    }

    if (miniPlayer) {
        [self dismissMiniPlayer];
        return;
    }

    /* start with the latest cover. a pending read will update both players. */
    miniPlayer = [[MenuBarPlayer alloc] initWithOwner:self];
    [miniPlayer displayCover:(__bridge CGImageRef)art.contents];
    [button highlight:YES];

    if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) {
        [NSApp activateIgnoringOtherApps:YES];
    }

    /* choose the panel height before the reveal captures its destination. */
    [self updateTransport];
    [miniPlayer positionAtButton:button];
    ShowPlayerWindow(miniPlayer);
}

- (void)windowDidResignKey:(NSNotification *)notification {
    if (notification.object == miniPlayer) {
        [self dismissMiniPlayer];
    }
}

- (void)dismissMiniPlayer {
    if (!miniPlayer) {
        return;
    }

    /* release the panel before it resigns key. the user can open a new
    panel while this one finishes sliding back to the menu bar. */
    MenuBarPlayer *panel = miniPlayer;
    miniPlayer = nil;
    panel.delegate = nil;
    [menuBarItem.button highlight:NO];

    if (closing) {
        [panel orderOut:nil];
    } else {
        [self setSpectrumPlaying:spectrumCapturing];
        hidePlayerWindow(panel);
    }
}

- (void)restorePlayer:(id)sender {
    [self dismissMiniPlayer];
    hiddenToMenuBar = NO;

    if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) {
        [NSApp activateIgnoringOtherApps:YES];
    }

    if (window.miniaturized) {
        [window deminiaturize:nil];
    }
    ShowPlayerWindow(window);

    /* the active server may have disconnected while the window was hidden. */
    for (NSString *part in floating) {
        if (!dockView.hidden || [part isEqual:@"player"]) {
            [floating[part] orderFront:nil];
        }
    }

    [self updateTransport];
}

- (BOOL)applicationShouldHandleReopen:(NSApplication *)application hasVisibleWindows:(BOOL)visible {
    /* a crowded menu bar can obscure the icon. the Dock must still work. */
    if (hiddenToMenuBar) {
        [self restorePlayer:nil];
        return NO;
    }
    return YES;
}
@end
