#import <AppKit/AppKit.h>
#import "LauncherPreferences.h"
#import "TerminalArguments.h"
#include "../shared/terminal-startup.h"
#include <notify.h>

namespace {
NSString *const graphical = @"graphical";
NSString *const terminal = @"terminal";
NSString *const custom = @"custom";
NSString *const appleTerminal = @"com.apple.Terminal";
NSString *const iterm = @"com.googlecode.iterm2";
NSString *const kitty = @"net.kovidgoyal.kitty";

constexpr CGFloat width = 286, height = 180, inset = 18, rowHeight = 35, rowWidth = width - 2 * inset;
constexpr CGFloat secondRowY = rowHeight + 6;

NSTextField *label(NSString *title, NSRect frame, NSFont *font, NSColor *color) {
    NSTextField *field = [NSTextField labelWithString:title];
    field.frame = frame;
    field.alignment = NSTextAlignmentCenter;
    field.font = font;
    field.textColor = color;
    return field;
}

NSView *background(NSView *content) {
#ifdef __MAC_26_0
    if (@available(macOS 26.0, *)) {
        NSGlassEffectView *glass = [[NSGlassEffectView alloc] initWithFrame:content.frame];
        glass.cornerRadius = 14;
        glass.contentView = content;
        return glass;
    }
#endif
    NSVisualEffectView *panel = [[NSVisualEffectView alloc] initWithFrame:content.frame];
    panel.material = NSVisualEffectMaterialPopover;
    panel.blendingMode = NSVisualEffectBlendingModeBehindWindow;
    [panel addSubview:content];
    return panel;
}

} // namespace

@interface LauncherView : NSView
@end
@implementation LauncherView
- (BOOL)isFlipped {
    return YES;
}
@end

/* keep every action reachable by Tab even when full keyboard access is off.
Return activates only the focused action. */
@interface ChooserButton : NSButton
@end

@implementation ChooserButton
- (BOOL)canBecomeKeyView {
    return self.enabled && !self.hiddenOrHasHiddenAncestor;
}
- (BOOL)acceptsFirstResponder {
    return YES;
}
- (void)keyDown:(NSEvent *)event {
    if ([event.charactersIgnoringModifiers isEqual:@"\r"] || [event.charactersIgnoringModifiers isEqual:@" "]) {
        [self performClick:nil];
    } else {
        [super keyDown:event];
    }
}
@end

/* the split control has independent keyboard and hover targets, but both
halves share the same background. */
@interface LaunchButton : ChooserButton
@property(nonatomic) BOOL split;
@end

@implementation LaunchButton {
    BOOL hovered;
}
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        self.bordered = NO;
        self.font = [NSFont systemFontOfSize:14 weight:NSFontWeightMedium];
        self.lineBreakMode = NSLineBreakByTruncatingTail;
        [self addTrackingArea:[[NSTrackingArea alloc]
                                  initWithRect:NSZeroRect
                                       options:NSTrackingMouseEnteredAndExited | NSTrackingInVisibleRect |
                                               NSTrackingActiveInKeyWindow
                                         owner:self
                                      userInfo:nil]];
    }
    return self;
}
- (void)mouseEntered:(NSEvent *)event {
    hovered = YES;
    self.needsDisplay = YES;
}
- (void)mouseExited:(NSEvent *)event {
    hovered = NO;
    self.needsDisplay = YES;
}
- (NSBezierPath *)shape {
    NSRect rect = self.bounds;
    if (self.split) {
        rect.size.width = rowWidth;
        rect.origin.x = inset - NSMinX(self.frame);
    }
    return [NSBezierPath bezierPathWithRoundedRect:rect xRadius:10 yRadius:10];
}
- (void)drawFocusRingMask {
    NSRectClip(self.bounds);
    [self.shape fill];
}
- (void)drawRect:(NSRect)dirty {
    NSRectClip(self.bounds);
    CGFloat opacity = self.highlighted ? 0.18 : hovered ? 0.12 : 0.065;
    [[NSColor.labelColor colorWithAlphaComponent:opacity] setFill];
    [self.shape fill];

    BOOL arrow = self.imagePosition == NSImageOnly;
    if (arrow) {
        [NSColor.separatorColor setFill];
        NSRectFillUsingOperation(NSMakeRect(0, 8, 1, rowHeight - 16), NSCompositingOperationSourceOver);
    }
    NSImage *image = self.image;
    if (!image) {
        [self.cell drawTitle:self.attributedTitle withFrame:self.bounds inView:self];
        return;
    }
    CGFloat center = arrow ? NSMidX(self.bounds) : 21;
    NSRect rect = NSMakeRect(round(center - image.size.width / 2), round((rowHeight - image.size.height) / 2),
                             image.size.width, image.size.height);
    [image drawInRect:rect
              fromRect:NSZeroRect
             operation:NSCompositingOperationSourceOver
              fraction:1
        respectFlipped:YES
                 hints:nil];
    if (!arrow) {
        NSRect title = NSMakeRect(40, 0, NSWidth(self.bounds) - 50, rowHeight);
        [self.cell drawTitle:self.attributedTitle withFrame:title inView:self];
    }
}
@end

namespace {
NSImage *symbol(NSString *name) {
    NSImage *image = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    NSImageSymbolConfiguration *style =
        [NSImageSymbolConfiguration configurationWithPaletteColors:@[ NSColor.labelColor ]];
    return [image imageWithSymbolConfiguration:style];
}

LaunchButton *actionButton(NSString *title, NSImage *image, CGFloat y, id target, SEL action) {
    LaunchButton *button = [[LaunchButton alloc] initWithFrame:NSMakeRect(inset, y, rowWidth, rowHeight)];
    button.title = title;
    button.image = image;
    button.alignment = NSTextAlignmentLeft;
    button.contentTintColor = NSColor.labelColor;
    button.imagePosition = NSImageLeading;
    button.target = target;
    button.action = action;
    return button;
}
} // namespace

@interface Launcher : NSObject <NSApplicationDelegate, NSWindowDelegate> {
    NSWindow *window;
    NSMenu *terminals;
    NSMenuItem *selectedTerminal;
    LaunchButton *terminalButton;
    NSButton *remember;
    NSTextField *hint;
    NSTextField *command;
    NSTextField *arguments;

    NSView *choices;
    NSView *waiting;
    NSURL *terminalScript;
    int startupToken;
}
@end

@implementation Launcher
- (void)applicationDidFinishLaunching:(NSNotification *)note {
    NSString *choice = AutomaticInterfaceForLaunch(NSUserDefaults.standardUserDefaults, NSEvent.modifierFlags);
    /* wait until AppKit is running before an automatic choice can terminate the launcher. */
    dispatch_async(dispatch_get_main_queue(), ^{
        [self startWithInterface:choice];
    });
}

- (void)startWithInterface:(NSString *)choice {
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    terminals = [NSMenu new];
    [self addTerminal:@"Terminal" identifier:appleTerminal];
    [self addTerminal:@"Alacritty" identifier:@"org.alacritty"];
    [self addTerminal:@"Ghostty" identifier:@"com.mitchellh.ghostty"];
    [self addTerminal:@"iTerm2" identifier:iterm];
    [self addTerminal:@"kitty" identifier:kitty];
    [terminals addItem:NSMenuItem.separatorItem];
    NSMenuItem *other = [terminals addItemWithTitle:@"Custom…" action:@selector(editCustom:) keyEquivalent:@""];
    other.representedObject = custom;
    other.target = self;

    NSString *preferred = [defaults stringForKey:@"PreferredTerminal"] ?: appleTerminal;
    NSInteger index = [terminals indexOfItemWithRepresentedObject:preferred];
    selectedTerminal = [terminals itemAtIndex:index < 0 ? 0 : index];
    selectedTerminal.state = NSControlStateValueOn;
    remember = [ChooserButton checkboxWithTitle:@"Remember my preference"
                                         target:self
                                         action:@selector(updateHint:)];

    if ([choice isEqual:graphical]) {
        remember.state = NSControlStateValueOn;
        [self openGraphical:nil];
        return;
    }
    /* prompt if the preferred terminal is no longer installed. */
    if ([choice isEqual:terminal] && index >= 0) {
        remember.state = NSControlStateValueOn;
        [self openTerminal:nil];
        return;
    }
    remember.state = NSControlStateValueOff;
    [self buildChooser];
    [self showChooser];
}

- (void)addTerminal:(NSString *)name identifier:(NSString *)identifier {
    NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
    NSURL *url = [workspace URLForApplicationWithBundleIdentifier:identifier];
    if (url) {
        NSMenuItem *item = [terminals addItemWithTitle:name
                                                action:@selector(selectTerminal:)
                                         keyEquivalent:@""];
        item.target = self;
        NSImage *icon = [workspace iconForFile:url.path];
        icon.size = NSMakeSize(18, 18);
        item.image = icon;
        item.representedObject = identifier;
    }
}

- (void)buildChooser {
    NSMenu *menu = [NSMenu new];
    NSMenu *application = [NSMenu new];
    [application addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    [application addItemWithTitle:@"Quit musikcube" action:@selector(terminate:) keyEquivalent:@"q"];
    [menu addItem:[NSMenuItem new]];
    menu.itemArray.firstObject.submenu = application;
    NSMenu *edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [menu addItem:[NSMenuItem new]];
    menu.itemArray.lastObject.submenu = edit;
    NSApp.mainMenu = menu;

    NSRect frame = NSMakeRect(0, 0, width, height);
    window = [[NSWindow alloc] initWithContentRect:frame
                                         styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                   NSWindowStyleMaskFullSizeContentView
                                           backing:NSBackingStoreBuffered
                                             defer:NO];
    window.releasedWhenClosed = NO;
    window.title = @"musikcube";
    window.titleVisibility = NSWindowTitleHidden;
    window.titlebarAppearsTransparent = YES;
    window.movableByWindowBackground = YES;
    window.opaque = NO;
    window.backgroundColor = NSColor.clearColor;
    window.delegate = self;
    [window standardWindowButton:NSWindowMiniaturizeButton].hidden = YES;
    [window standardWindowButton:NSWindowZoomButton].hidden = YES;

    NSView *content = [[LauncherView alloc] initWithFrame:frame];
    content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    window.contentView = background(content);
    NSImageView *icon = [NSImageView imageViewWithImage:NSApp.applicationIconImage];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.frame = NSMakeRect(74, 10, 40, 40);
    [content addSubview:icon];
    [content addSubview:label(@"musikcube", NSMakeRect(117, 18, 100, 23),
                              [NSFont systemFontOfSize:18 weight:NSFontWeightSemibold], NSColor.labelColor)];

    choices = [[LauncherView alloc] initWithFrame:NSMakeRect(0, 58, width, secondRowY + rowHeight)];
    [content addSubview:choices];
    terminalButton = actionButton(@"", nil, 0, self, @selector(openTerminal:));
    [terminalButton setFrameSize:NSMakeSize(rowWidth - rowHeight, rowHeight)];
    [self updateTerminalButton];
    [choices addSubview:terminalButton];

    LaunchButton *arrow =
        actionButton(@"", symbol(@"chevron.down"), 0, self, @selector(showTerminals:));
    arrow.frame = NSMakeRect(NSMaxX(terminalButton.frame), 0, rowHeight, rowHeight);
    terminalButton.split = YES;
    arrow.split = YES;
    arrow.imagePosition = NSImageOnly;
    arrow.toolTip = @"Choose terminal app";
    [arrow setAccessibilityLabel:arrow.toolTip];
    [choices addSubview:arrow];

    NSButton *desktop =
        actionButton(@"Open desktop player", symbol(@"music.note.tv"), secondRowY, self, @selector(openGraphical:));
    [choices addSubview:desktop];

    [remember sizeToFit];
    [remember setFrameOrigin:NSMakePoint(floor((width - NSWidth(remember.frame)) / 2), 147)];
    [content addSubview:remember];
    hint = label(@"Hold ⌥ Option at launch to reset it.", NSMakeRect(0, 169, width, 18),
                 [NSFont systemFontOfSize:12], NSColor.secondaryLabelColor);
    [content addSubview:hint];
    [self updateHint:nil];

    [window center];
}

- (void)showChooser {
    [NSApp activateIgnoringOtherApps:YES];
    [window makeKeyAndOrderFront:nil];
}

- (void)updateHint:(id)sender {
    hint.hidden = remember.state != NSControlStateValueOn;
    NSRect frame = window.frame;
    CGFloat h = height + (hint.hidden ? 0 : 20);
    frame.origin.y += frame.size.height - h;
    frame.size.height = h;
    [window setFrame:frame display:YES];
}

- (void)showTerminals:(NSButton *)sender {
    [terminals popUpMenuPositioningItem:nil
                             atLocation:NSMakePoint(0, NSHeight(sender.bounds) + 4)
                                 inView:sender];
}

- (void)updateTerminalButton {
    /* the menu uses smaller icons. size a copy for the launch button. */
    NSImage *icon = [selectedTerminal.image copy];
    icon.size = NSMakeSize(22, 22);
    terminalButton.image = icon ?: symbol(@"terminal");

    terminalButton.title = [@"Open in " stringByAppendingString:self.terminalName];
}

- (NSString *)terminalName {
    NSString *name = selectedTerminal.title;
    if ([selectedTerminal.representedObject isEqual:custom]) {
        NSString *path = [NSUserDefaults.standardUserDefaults stringForKey:@"TerminalCommand"];
        name = path.lastPathComponent;
        if ([name.pathExtension.lowercaseString isEqual:@"app"]) {
            name = name.stringByDeletingPathExtension;
        }
    }
    return name.length ? name : @"custom terminal";
}

- (void)selectTerminal:(NSMenuItem *)item {
    selectedTerminal.state = NSControlStateValueOff;
    selectedTerminal = item;
    item.state = NSControlStateValueOn;
    [NSUserDefaults.standardUserDefaults setObject:item.representedObject forKey:@"PreferredTerminal"];
    [self updateTerminalButton];
}

- (void)editCustom:(NSMenuItem *)sender {
    NSPanel *sheet = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 370, 225)
                                                styleMask:NSWindowStyleMaskTitled
                                                  backing:NSBackingStoreBuffered
                                                    defer:NO];
    sheet.title = @"Custom terminal";
    NSView *form = [[LauncherView alloc] initWithFrame:sheet.contentView.bounds];
    sheet.contentView = form;

    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    NSTextField *caption = [NSTextField labelWithString:@"App or executable"];
    caption.frame = NSMakeRect(20, 16, 330, 18);
    [form addSubview:caption];
    command = [NSTextField textFieldWithString:[defaults stringForKey:@"TerminalCommand"] ?: @""];
    command.frame = NSMakeRect(20, 38, 239, 25);
    command.placeholderString = @"Path to app or executable";
    [command setAccessibilityLabel:caption.stringValue];
    [form addSubview:command];
    NSButton *browse = [NSButton buttonWithTitle:@"Browse…" target:self action:@selector(browse:)];
    browse.frame = NSMakeRect(265, 36, 87, 29);
    [form addSubview:browse];

    NSTextField *args = [NSTextField labelWithString:@"Arguments"];
    args.frame = NSMakeRect(20, 75, 330, 18);
    [form addSubview:args];
    arguments = [NSTextField textFieldWithString:[defaults stringForKey:@"TerminalArguments"] ?: @""];
    arguments.frame = NSMakeRect(20, 97, 330, 25);
    arguments.placeholderString = @"-e {musikcube}";
    [arguments setAccessibilityLabel:args.stringValue];
    [form addSubview:arguments];
    NSTextField *help =
        label(@"Use {musikcube} for the player command or omit it to append the command.",
              NSMakeRect(20, 129, 330, 36), [NSFont systemFontOfSize:12], NSColor.secondaryLabelColor);
    help.alignment = NSTextAlignmentLeft;
    help.lineBreakMode = NSLineBreakByWordWrapping;
    [form addSubview:help];

    NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelOperation:)];
    cancel.keyEquivalent = @"\e";
    cancel.frame = NSMakeRect(170, 180, 88, 28);
    [form addSubview:cancel];
    NSButton *save = [NSButton buttonWithTitle:@"Save" target:self action:@selector(saveCustom:)];
    save.keyEquivalent = @"\r";
    save.frame = NSMakeRect(264, 180, 88, 28);
    [form addSubview:save];
    sheet.initialFirstResponder = command;
    [window beginSheet:sheet
        completionHandler:^(NSModalResponse response) {
            self->command = nil;
            self->arguments = nil;
        }];
}

- (void)saveCustom:(id)sender {
    NSString *path = command.stringValue.stringByExpandingTildeInPath;
    BOOL directory = NO;
    NSFileManager *files = NSFileManager.defaultManager;
    BOOL valid =
        path.isAbsolutePath && [files fileExistsAtPath:path isDirectory:&directory] &&
        (directory ? [NSBundle bundleWithPath:path].executableURL != nil : [files isExecutableFileAtPath:path]);
    if (!valid || !TerminalArguments(arguments.stringValue, @[ @"musikcube" ])) {
        NSAlert *alert = [NSAlert new];
        alert.messageText = valid ? @"Check for an unfinished quote or escape in the arguments."
                                  : @"Choose an app or enter the full path to an executable.";
        [alert runModal];
        [window.attachedSheet makeFirstResponder:valid ? arguments : command];
        return;
    }
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    [defaults setObject:command.stringValue forKey:@"TerminalCommand"];
    [defaults setObject:arguments.stringValue forKey:@"TerminalArguments"];
    [self selectTerminal:terminals.itemArray.lastObject];
    [window endSheet:window.attachedSheet];
}

- (void)browse:(id)sender {
    NSOpenPanel *panel = NSOpenPanel.openPanel;
    panel.prompt = @"Choose";
    if ([panel runModal] == NSModalResponseOK) {
        command.stringValue = panel.URL.path;
    }
}

- (void)cancelOperation:(id)sender {
    if (window.attachedSheet) {
        [window endSheet:window.attachedSheet];
    } else if (waiting) {
        [self stopWaiting];
        [self returnToChooser];
    } else {
        [window close];
    }
}

- (void)windowWillClose:(NSNotification *)note {
    [NSApp terminate:nil];
}

- (void)returnToChooser {
    [NSUserDefaults.standardUserDefaults removeObjectForKey:preferredInterfaceKey];
    remember.state = NSControlStateValueOff;
    if (!window) {
        [self buildChooser];
    }
    [self updateHint:nil];
    [self showChooser];
    [window makeFirstResponder:terminalButton];
}

- (void)failed:(NSString *)message {
    [self returnToChooser];
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"Couldn’t open musikcube";
    alert.informativeText = message;
    [alert runModal];
}

- (void)finish:(NSString *)choice error:(NSError *)error {
    if (error) {
        [self failed:error.localizedDescription];
        return;
    }
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    if (window && ![[defaults stringForKey:preferredInterfaceKey] isEqual:choice]) {
        if (remember.state == NSControlStateValueOn) {
            [defaults setObject:choice forKey:preferredInterfaceKey];
        } else {
            [defaults removeObjectForKey:preferredInterfaceKey];
        }
    }
    [NSApp terminate:nil];
}

- (void)openGraphical:(id)sender {
    /* opening a bare executable through Finder would create a terminal window. */
    NSURL *directory = NSBundle.mainBundle.executableURL.URLByDeletingLastPathComponent;
    NSURL *player = [directory URLByAppendingPathComponent:@"musikcube"];
    NSError *error = nil;
    [NSTask launchedTaskWithExecutableURL:player arguments:@[] error:&error terminationHandler:nil];
    [self finish:graphical error:error];
}

- (void)stopWaiting {
    if (!waiting) {
        return;
    }
    if (notify_cancel(startupToken) != NOTIFY_STATUS_OK) {
        NSLog(@"Couldn’t stop monitoring the terminal player.");
    }
    [waiting removeFromSuperview];
    waiting = nil;
    choices.hidden = NO;
    remember.enabled = YES;
    if (terminalScript) {
        NSError *error = nil;
        if (![NSFileManager.defaultManager removeItemAtURL:terminalScript error:&error]) {
            NSLog(@"Couldn’t remove the terminal command. %@", error);
        }
        terminalScript = nil;
    }
}

- (void)applicationWillTerminate:(NSNotification *)note {
    [self stopWaiting];
}

/* a terminal may accept a command without ever running it. allow cancellation
without imposing a deadline on login or shell initialization. */
- (void)showPendingLaunch {
    if (!window) {
        [self buildChooser];
    }
    choices.hidden = YES;
    remember.enabled = NO;
    waiting = [[LauncherView alloc] initWithFrame:choices.frame];
    [choices.superview addSubview:waiting];

    NSImageView *icon = [NSImageView imageViewWithImage:terminalButton.image];
    icon.frame = NSMakeRect(inset + 10, 7, 22, 22);
    [waiting addSubview:icon];

    NSString *title = [NSString stringWithFormat:@"Opening in %@…", self.terminalName];
    NSTextField *status = label(title, NSMakeRect(inset + 38, 9, rowWidth - 78, 20),
                                [NSFont systemFontOfSize:14 weight:NSFontWeightMedium], NSColor.labelColor);
    status.alignment = NSTextAlignmentLeft;
    status.lineBreakMode = NSLineBreakByTruncatingTail;
    [waiting addSubview:status];

    NSRect spinnerFrame = NSMakeRect(width - inset - 26, 10, 16, 16);
    NSProgressIndicator *spinner = [[NSProgressIndicator alloc] initWithFrame:spinnerFrame];
    spinner.style = NSProgressIndicatorStyleSpinning;
    spinner.controlSize = NSControlSizeSmall;
    [waiting addSubview:spinner];
    [spinner startAnimation:nil];

    LaunchButton *cancel = actionButton(@"Cancel", nil, secondRowY, self, @selector(cancelOperation:));
    cancel.alignment = NSTextAlignmentCenter;
    cancel.imagePosition = NSNoImage;
    cancel.keyEquivalent = @"\e";
    [waiting addSubview:cancel];

    if (!window.visible) {
        [self showChooser];
    }
    [window makeFirstResponder:cancel];
}

- (BOOL)waitForPlayer:(NSString *)launchId {
    /* macOS can unmount a translocated app when the launcher quits. the terminal
    may still be starting its login shell when NSWorkspace reports success. */
    const auto name = musik::cube::TerminalStartupNotification(launchId.UTF8String);
    auto started = ^(int token) {
        if (self->waiting && token == self->startupToken) {
            [self stopWaiting];
            [self finish:terminal error:nil];
        }
    };
    if (notify_register_dispatch(name.c_str(), &startupToken, dispatch_get_main_queue(), started) != NOTIFY_STATUS_OK) {
        [self failed:@"Couldn’t monitor startup of the terminal player."];
        return NO;
    }

    [self showPendingLaunch];
    return YES;
}

- (void)openTerminal:(id)sender {
    NSURL *tui = [NSBundle.mainBundle.resourceURL URLByAppendingPathComponent:@"musikcore/musikcube"];
    if (![NSFileManager.defaultManager isExecutableFileAtPath:tui.path]) {
        [self failed:@"The bundled musikcube executable is missing."];
        return;
    }

    NSString *launchId = NSUUID.UUID.UUIDString;
    NSArray *player = @[ tui.path, @(musik::cube::TerminalStartupOption), launchId ];
    NSWorkspace *workspace = NSWorkspace.sharedWorkspace;
    NSWorkspaceOpenConfiguration *config = NSWorkspaceOpenConfiguration.configuration;
    NSString *identifier = selectedTerminal.representedObject;
    NSURL *app = nil;
    BOOL direct = NO;
    if ([identifier isEqual:custom]) {
        NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
        NSString *path = [defaults stringForKey:@"TerminalCommand"].stringByExpandingTildeInPath;
        if (!path.isAbsolutePath) {
            [self failed:@"Choose a terminal app or enter the full path to its executable."];
            return;
        }
        app = [NSURL fileURLWithPath:path];
        NSArray *args = TerminalArguments([defaults stringForKey:@"TerminalArguments"], player);
        if (!args) {
            [self failed:@"Check for an unfinished quote or escape in the arguments."];
            return;
        }
        direct = ![path.pathExtension.lowercaseString isEqual:@"app"];
        config.arguments = args;
    } else {
        app = [workspace URLForApplicationWithBundleIdentifier:identifier];
        if (!app) {
            [self failed:@"The selected terminal app is no longer installed."];
            return;
        }
        if ([identifier isEqual:appleTerminal]) {
            /* Terminal sends the path as input at startup. an interactive shell
            can consume part of it while initializing. isolate this session. */
            config.arguments = @[ @"-Shell", @"/bin/sh", @"-ApplePersistenceIgnoreState", @"YES" ];
        } else if (![identifier isEqual:iterm]) {
            config.arguments = [identifier isEqual:kitty] ? player : [@[ @"-e" ] arrayByAddingObjectsFromArray:player];
        }
    }

    if (![self waitForPlayer:launchId]) {
        return;
    }

    /* ignore late errors after cancellation or a new launch. */
    const int token = startupToken;
    auto failed = ^(NSError *error) {
        if (self->waiting && token == self->startupToken) {
            [self stopWaiting];
            [self failed:error.localizedDescription];
        }
    };

    if (direct) {
        NSError *error = nil;
        [NSTask launchedTaskWithExecutableURL:app
                                    arguments:config.arguments
                                        error:&error
                           terminationHandler:nil];
        if (error) {
            failed(error);
        }
        return;
    }

    config.createsNewApplicationInstance = ![identifier isEqual:iterm];
    auto completion = ^(NSRunningApplication *, NSError *error) {
        if (error) {
            dispatch_async(dispatch_get_main_queue(), ^{
                failed(error);
            });
        }
    };
    if ([identifier isEqual:appleTerminal] || [identifier isEqual:iterm]) {
        /* these terminals open documents and cannot pass arguments to an
        executable. the command runs the bundled player in place. */
        NSError *error = nil;
        NSURL *script = WriteTerminalCommand(player, &error);
        if (!script) {
            failed(error);
            return;
        }
        terminalScript = script;
        [workspace openURLs:@[ script ]
            withApplicationAtURL:app
                   configuration:config
               completionHandler:completion];
    } else {
        [workspace openApplicationAtURL:app configuration:config completionHandler:completion];
    }
}
@end

#ifndef APPKIT_TEST
int main() {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        Launcher *__attribute__((objc_precise_lifetime)) delegate = [Launcher new];
        app.delegate = delegate;
        [app run];
    }
    return 0;
}
#endif
