#import <Carbon/Carbon.h>
#import <QuartzCore/QuartzCore.h>
#import "MenuBarPlayer.h"
#include "ScanIndicator.h"
#import "LauncherPreferences.h"
#import "TerminalArguments.h"
#include "shared/fixture.h"
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <sys/file.h>

constexpr int scrollPlaylistCount = 24;

std::optional<double> sidebarTestTime;
std::optional<bool> scanTestReduceMotion;
@interface SourceTable (TestFrames)
- (void)advanceFrame;
@end

static void check(bool condition, const char *why);

@interface Browser (ScanTests)
- (void)applyDataRefresh;
- (BOOL)dispatchingChanges;
- (void)readSidebarIncludingSources:(BOOL)includeSources;
- (void)refreshQueue:(appkit::DataRefresh::Queue)work;
- (void)commitPlaylistName:(NSString *)name;
- (void)openLocal:(musik::cube::LibraryId)identity;
- (void)indexerEvent:(const mc_indexer_event &)event forLibrary:(musik::cube::LibraryId)identity;
@end

@implementation Browser (DispatchTests)
- (BOOL)dispatchingChanges {
    return dispatching;
}
@end

/* the background window is always transparent. simulate exposure without taking focus. */
@interface TestBrowser : Browser
@property(nonatomic) BOOL holdScanFinish;
@property(nonatomic) BOOL holdPlaylistReads;
@property(nonatomic) BOOL scanFinished;
@property(nonatomic) BOOL obscured;
@property(nonatomic) BOOL loadingRows;
@property(nonatomic) NSUInteger sidebarReloads;
@property(nonatomic) NSUInteger sourceReads, playlistReads, trackReads, queueMetadataReads;
@end
@implementation TestBrowser
- (void)refreshQueue:(appkit::DataRefresh::Queue)work {
    if (work == appkit::DataRefresh::Queue::Metadata || work == appkit::DataRefresh::Queue::MetadataAndTotals) {
        ++_queueMetadataReads;
    }
    [super refreshQueue:work];
}
- (void)readSidebarIncludingSources:(BOOL)includeSources {
    check(!self.dispatchingChanges, "sidebar reads wait for dispatch");
    if (self.holdPlaylistReads && !includeSources) {
        return;
    }
    ++_playlistReads;
    _sourceReads += includeSources;
    [super readSidebarIncludingSources:includeSources];
}
- (void)refreshTracks {
    check(!self.dispatchingChanges, "track reads wait for dispatch");
    ++_trackReads;
    [super refreshTracks];
}
- (void)applyDataRefresh {
    auto reads = _trackReads;
    auto lists = _playlistReads;
    [super applyDataRefresh];
    check(_trackReads <= reads + 1 && _playlistReads <= lists + 1, "one browser read per component per dispatch");
}
- (void)indexerEvent:(const mc_indexer_event &)event forLibrary:(musik::cube::LibraryId)identity {
    /* hold completion so the final full refresh cannot satisfy an intermediate check. */
    if (self.holdScanFinish && !identity && event.type == MC_INDEXER_FINISHED) {
        self.scanFinished = YES;
        return;
    }
    [super indexerEvent:event forLibrary:identity];
}
- (TrackRow)trackRow:(NSInteger)row {
    return self.loadingRows ? TrackRow{} : [super trackRow:row];
}
- (void)reloadSidebar {
    ++_sidebarReloads;
    [super reloadSidebar];
}
- (BOOL)spectrumVisible {
    return !self.obscured;
}
@end

/* posting to WindowServer can transform a synthetic mouse-up while the desktop
is scaled. feed the tracking loop the same window coordinates as the mouse-down. */
static NSMutableArray<NSEvent *> *mouseEvents;
@interface TestApplication : NSApplication
@end
@implementation TestApplication
- (NSEvent *)nextEventMatchingMask:(NSEventMask)mask
                         untilDate:(NSDate *)limit
                            inMode:(NSRunLoopMode)mode
                           dequeue:(BOOL)dequeue {
    NSEvent *next = mouseEvents.firstObject;
    if (next && (mask & NSEventMaskFromType(next.type))) {
        if (dequeue) {
            [mouseEvents removeObjectAtIndex:0];
        }
        return next;
    }
    return [super nextEventMatchingMask:mask untilDate:limit inMode:mode dequeue:dequeue];
}
@end

@interface MiddleClick : NSObject
@property(nonatomic) NSPoint locationInWindow;
@end
@implementation MiddleClick
- (NSInteger)buttonNumber {
    return kCGMouseButtonCenter;
}
@end

@interface TestDrop : NSObject
@property(nonatomic, strong) NSPasteboard *draggingPasteboard;
@end
@implementation TestDrop
@end
@interface SmartPlaylistEditor (RequestTests)
- (void)countMatches;
- (void)status:(NSString *)text error:(BOOL)error;
@end
@interface NSStackView (PluginFeedbackTests)
- (void)showError:(NSString *)text;
@end
@interface TrackResults (SummaryTests)
+ (NSString *)summaryForCount:(size_t)count seconds:(double)seconds bytes:(uint64_t)bytes;
@end

@interface MenuBarPlayer (ArtworkTests)
- (NSAnimation *)transitionToCover:(CGImageRef)cover animated:(BOOL)animate;
@end

@implementation Spectrum (MiniPlayerTests)
- (void)fillMeter:(float)level {
    levels.fill(level);
    self.needsDisplay = YES;
}
@end

@interface Browser (TransportTests)
- (NSMenu *)settingsMenu;
- (NSMenu *)addLibraryMenu;
- (NSMenu *)menuBarCommands;
- (void)displayArtwork:(NSImage *)image;
- (void)displayTrack:(mc_playback_transport_state)state stream:(mc_playback_stream_state)stream;
@end
@interface Browser (DockTests)
- (void)floatPane:(NSString *)part at:(NSPoint)point;
@end

static void check(bool condition, const char *why) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", why);
        fflush(stderr);
        /* a check can fail inside a callback. running static destructors with
        live workers can unload plugins before their last use. */
        std::_Exit(EXIT_FAILURE);
    }
}

bool PrepareBackgroundWindow(NSWindow *window) {
    if (NSApp.activationPolicy == NSApplicationActivationPolicyRegular) {
        return false;
    }

    /* AppKit needs ordered windows for layout and sheets. keep them invisible and out of input routing. */
    window.animationBehavior = NSWindowAnimationBehaviorNone;
    window.ignoresMouseEvents = YES;
    window.alphaValue = 0;
    return true;
}

static bool centered(NSWindow *dialog, NSWindow *owner) {
    CGFloat dx = NSMidX(dialog.frame) - NSMidX(owner.frame);
    CGFloat dy = NSMidY(dialog.frame) - NSMidY(owner.frame);
    if (std::abs(dx) > 1 || std::abs(dy) > 1) {
        fprintf(stderr, "dialog offset %.1f %.1f, height %.1f\n", dx, dy, NSHeight(dialog.frame));
        return false;
    }
    return true;
}

static NSView *findView(NSView *view, NSString *identifier) {
    if ([view.identifier isEqual:identifier]) {
        return view;
    }
    for (NSView *child in view.subviews) {
        if (NSView *found = findView(child, identifier)) {
            return found;
        }
    }
    return nil;
}

static NSControl *findControl(NSView *view, NSString *identifier) {
    NSView *found = findView(view, identifier);
    return [found isKindOfClass:NSControl.class] ? (NSControl *)found : nil;
}

/* measure unconstrained lines independently of any truncation on the actual field. */
static bool showsEntireMessage(NSTextField *field) {
    [field.window layoutIfNeeded];
    NSTextField *probe = [NSTextField wrappingLabelWithString:field.stringValue];
    probe.font = field.font;
    probe.preferredMaxLayoutWidth = NSWidth(field.bounds);
    return NSHeight(field.bounds) >= probe.intrinsicContentSize.height &&
           NSContainsRect(field.window.contentView.bounds, [field convertRect:field.bounds toView:nil]);
}

/* keep inspection of private application state in the native test target. */
@implementation Browser (NativeChecks)
static void checkAdvancedSettings(Browser *app) {
    auto open = [&] {
        NSMenuItem *entry = [[app settingsMenu] itemWithTitle:@"Advanced…"];
        check(entry && [NSApp sendAction:entry.action to:entry.target from:entry],
              "open Advanced Settings from the gear menu");
        [app->settingsPanel layoutIfNeeded];
        check([app->settingsPanel.title isEqual:@"Advanced Settings"] &&
                  centered(app->settingsPanel, app->window),
              "advanced settings open centered over a remote library");
    };
    auto field = [&](NSString *key) {
        NSControl *editor = findControl(app->settingsPanel.contentView, key);
        check(editor != nil, key.UTF8String);
        return editor;
    };
    auto box = [&](NSString *key) { return (NSButton *)field(key); };
    auto click = [&](NSString *key) { [box(key) performClick:nil]; };
    api::Settings settings(MC_SETTINGS_APPLICATION);
    open();
    check(!box(@"SaveSessionOnExit").state && !box(@"ResumePlaybackOnStartup").enabled,
          "an existing opt-out disables automatic playback");
    check(field(@"CrossfadeDurationMs").intValue == 1500 &&
              field(@"PlaybackTrackQueryTimeoutMs").intValue == 30000 &&
              field(@"IndexerThreadCount").intValue == 4 &&
              field(@"IndexerTransactionInterval").intValue == 300 &&
              !box(@"IndexerLogEnabled").state,
          "the advanced fields use the playback and scanner defaults");
    check([field(@"AuddioApiToken") isKindOfClass:NSSecureTextField.class], "the lyrics token is masked");
    click(@"SaveSessionOnExit");
    check(box(@"ResumePlaybackOnStartup").enabled && !box(@"ResumePlaybackOnStartup").state,
          "enabling queue restoration does not enable automatic playback");
    click(@"ResumePlaybackOnStartup");
    click(@"SaveSessionOnExit");
    check(!box(@"ResumePlaybackOnStartup").enabled && box(@"ResumePlaybackOnStartup").state,
          "turning off queue restoration preserves the resume choice");
    click(@"cancel");
    open();
    check(!box(@"SaveSessionOnExit").state && !box(@"ResumePlaybackOnStartup").state,
          "Cancel discards the draft");
    click(@"SaveSessionOnExit");
    field(@"CrossfadeDurationMs").stringValue = @"2000";
    field(@"AuddioApiToken").stringValue = @"test-token";
    field(@"IndexerThreadCount").stringValue = @"33";
    NSControl *search = field(@"advancedSearch");
    auto filter = [&](NSString *text) {
        search.stringValue = text;
        [search sendAction:search.action to:search.target];
        [app->settingsPanel layoutIfNeeded];
    };
    NSControl *first = field(@"SaveSessionOnExit");
    NSControl *last = field(@"AuddioApiToken");
    NSScrollView *scroll = first.enclosingScrollView;
    check(scroll.hasVerticalScroller && last.enclosingScrollView == scroll && !search.enclosingScrollView &&
              !field(@"apply").enclosingScrollView && !field(@"cancel").enclosingScrollView,
          "only the advanced settings rows scroll");

    /* exercise overflow even when the entire schema fits on this display. */
    [scroll.heightAnchor constraintEqualToConstant:120].active = YES;
    [app->settingsPanel layoutIfNeeded];
    auto visible = [](NSView *view) { return NSIntersectsRect(view.visibleRect, view.bounds); };
    check(visible(first) && !visible(last), "the limited viewport starts on the first setting");
    [last scrollRectToVisible:last.bounds];
    check(!visible(first) && visible(last), "the last setting is reachable by scrolling");
    filter(@"savesession");
    check(visible(first) && NSHeight(scroll.documentView.frame) <= scroll.contentSize.height,
          "filtering a scrolled list brings the matching row into view and removes excess scroll space");
    check(!field(@"SaveSessionOnExit").hiddenOrHasHiddenAncestor &&
              field(@"IndexerThreadCount").hiddenOrHasHiddenAncestor,
          "search matches a raw setting key");
    filter(@"duration");
    check(!field(@"CrossfadeDurationMs").hiddenOrHasHiddenAncestor &&
              field(@"SaveSessionOnExit").hiddenOrHasHiddenAncestor &&
              field(@"CrossfadeDurationMs").intValue == 2000,
          "search matches labels and keeps unsaved edits");
    click(@"apply");
    check(app->settingsPanel.visible && !search.stringValue.length &&
              !field(@"IndexerThreadCount").hiddenOrHasHiddenAncestor &&
              visible(field(@"IndexerThreadCount")) &&
              [field(@"advancedError").stringValue containsString:@"32"] &&
              !settings.GetBool("SaveSessionOnExit", true) &&
              settings.GetInt("CrossfadeDurationMs", 1500) == 1500,
          "an invalid scanner limit blocks the entire batch");
    field(@"IndexerThreadCount").stringValue = @"4";
    click(@"apply");
    check(!app->settingsPanel.visible && settings.GetBool("SaveSessionOnExit", false) &&
              !settings.GetBool("ResumePlaybackOnStartup", true) &&
              settings.GetInt("CrossfadeDurationMs") == 2000,
          "Apply enables queue restoration without autoplay");
    open();
    check(box(@"SaveSessionOnExit").state && box(@"ResumePlaybackOnStartup").enabled &&
              [field(@"AuddioApiToken").stringValue isEqual:@"test-token"],
          "reopening displays the applied values");
    field(@"AuddioApiToken").stringValue = @"";
    field(@"CrossfadeDurationMs").stringValue = @"1500";
    click(@"apply");
    check(!app->settingsPanel.visible && settings.GetString("AuddioApiToken").empty(),
          "the lyrics token can be cleared");
}

static void checkServerSettings(Browser *app) {
    NSMenuItem *entry =
        [[NSApp.mainMenu itemWithTitle:@"Library"].submenu itemWithTitle:@"Local Server Settings…"];
    auto open = [&] {
        [NSApp sendAction:entry.action to:entry.target from:entry];
        [app->settingsPanel layoutIfNeeded];
        check([app->settingsPanel.title isEqual:@"Local Server Settings"] &&
                  centered(app->settingsPanel, app->window),
              "open local server settings from a remote library");
    };
    auto field = [&](NSString *key) {
        NSControl *control = findControl(app->settingsPanel.contentView, key);
        check(control != nil, key.UTF8String);
        return control;
    };
    open();
    auto bounds = [&](NSString *key) {
        NSControl *control = field(key);
        return [control convertRect:control.bounds toView:nil];
    };
    auto incoming = [&] { return (NSButton *)field(@"allowIncoming"); };
    check([incoming().title isEqual:@"Allow incoming remote connections"] &&
              NSMinY(bounds(@"allowIncoming")) > NSMaxY(bounds(@"websocket_server_port")) &&
              NSMaxY(bounds(@"use_ipv6")) < NSMinY(bounds(@"transcoder_max_active_count")) &&
              NSMinY(bounds(@"transcoder_synchronous")) > NSMaxY(bounds(@"apply")),
          "one checkbox above the ports controls incoming connections and the other options stay below");
    check([field(@"password") isKindOfClass:NSSecureTextField.class] &&
              [field(@"password").stringValue isEqual:@"example"] && incoming().state == NSControlStateValueOff,
          "server settings show the local plugin's masked password and disabled listeners");
    field(@"password").stringValue = @"draft";
    [incoming() performClick:nil];
    field(@"http_server_port").stringValue = field(@"websocket_server_port").stringValue;
    [field(@"apply") performClick:nil];
    check(app->settingsPanel.visible && [field(@"serverError").stringValue containsString:@"different ports"],
          "enabled listeners cannot share a port");
    [field(@"cancel") performClick:nil];
    open();
    check([field(@"password").stringValue isEqual:@"example"] && incoming().state == NSControlStateValueOff,
          "a rejected batch and Cancel leave the local server untouched");
    for (NSString *key in @[ @"websocket_server_port", @"transcoder_max_active_count" ]) {
        NSString *original = field(key).stringValue;
        field(key).stringValue = @"100001";
        [field(@"apply") performClick:nil];
        check(app->settingsPanel.visible && [field(@"serverError").stringValue containsString:@"whole number"],
              "port and transcode limits honor the plugin's ranges");
        field(key).stringValue = original;
    }
    field(@"transcoder_cache_count").stringValue = @"37";
    field(@"transcoder_max_active_count").stringValue = @"2";
    [field(@"transcoder_synchronous") performClick:nil];
    int synchronous = field(@"transcoder_synchronous").intValue;
    [field(@"apply") performClick:nil];
    check(!app->settingsPanel.visible && [app browsingRemote],
          "applying local settings keeps the remote selected");
    open();
    check(field(@"transcoder_cache_count").intValue == 37 &&
              field(@"transcoder_max_active_count").intValue == 2 &&
              field(@"transcoder_synchronous").intValue == synchronous,
          "the local server plugin returns the applied transcoding settings");
    [field(@"apply") performClick:nil];
    check(!app->settingsPanel.visible, "unchanged settings close cleanly");

    /* simulate a profile that enabled only the metadata server through Plugins. */
    check(api::WritePluginSetting(*app->core, "9fc897a3-dfd5-4524-a0fc-b02f46aea4a9",
                                  "websocket_server_enabled", true) == MC_OK,
          "prepare independently configured listeners");
    open();
    check(incoming().state == NSControlStateValueMixed, "a partially enabled server is shown as mixed");
    [field(@"apply") performClick:nil];
    open();
    check(incoming().state == NSControlStateValueMixed, "Apply preserves untouched independent settings");
    [incoming() performClick:nil];
    check(incoming().state == NSControlStateValueOn, "the first click enables both listeners");
    field(@"password").stringValue = NSUUID.UUID.UUIDString;
    [field(@"apply") performClick:nil];
    check(!app->settingsPanel.visible, "start both local listeners on the test ports");
    open();
    check(incoming().state == NSControlStateValueOn, "both listeners are enabled after reopening");
    [incoming() performClick:nil];
    field(@"password").stringValue = @"example";
    [field(@"apply") performClick:nil];
    check(!app->settingsPanel.visible, "stop both local listeners");
    open();
    check(incoming().state == NSControlStateValueOff, "both listeners are disabled after reopening");
    [field(@"cancel") performClick:nil];
}

static void checkPluginSettings(Browser *app) {
    auto control = [&](NSString *key) {
        NSControl *view = findControl(app->settingsPanel.contentView, key);
        check(view != nil, key.UTF8String);
        return view;
    };
    NSPopUpButton *picker = (NSPopUpButton *)control(@"pluginPicker");
    auto select = [&](NSString *name) {
        [picker selectItemWithTitle:name];
        check([picker.titleOfSelectedItem isEqual:name], "plugin is listed");
        [picker sendAction:picker.action to:picker.target];
        [app->settingsPanel layoutIfNeeded];
        check(centered(app->settingsPanel, app->window), "resized plugin settings stay centered");
    };
    auto edit = [&](NSTextField *field, NSString *valid, NSString *invalid) {
        check([app->settingsPanel makeFirstResponder:field], "plugin field accepts keyboard focus");
        NSTextView *editor = (NSTextView *)field.currentEditor;
        check(editor != nil, "plugin field has an active editor");
        [editor insertText:valid replacementRange:NSMakeRange(0, editor.string.length)];
        check([editor.string isEqual:valid], "field accepts input of its declared type");
        [editor insertText:invalid replacementRange:NSMakeRange(0, editor.string.length)];
        check([editor.string isEqual:valid], "invalid pasted text leaves a valid edit intact");
        [app->settingsPanel makeFirstResponder:nil];
    };
    select(@"Remote Server");
    CGFloat largeHeight = NSHeight(app->settingsPanel.frame);
    NSControl *password = control(@"password");
    NSScrollView *scroll = password.enclosingScrollView;
    check(scroll.hasVerticalScroller && NSHeight(scroll.documentView.frame) > scroll.contentSize.height,
          "large plugin forms scroll instead of expanding the panel");
    check(!NSIsEmptyRect(control(@"websocket_server_port").visibleRect), "long form opens at the first row");
    [password scrollRectToVisible:password.bounds];
    check(!NSIsEmptyRect(password.visibleRect), "the password is reachable");
    NSControl *option = control(@"websocket_server_enabled");
    check(NSMaxY([option convertRect:option.bounds toView:nil]) < NSMinY([password convertRect:password.bounds
                                                                                        toView:nil]),
          "the plugin form groups checkboxes after text and numeric fields");
    check([password isKindOfClass:NSSecureTextField.class] && [password.stringValue isEqual:@"example"],
          "server password is masked");
    password.stringValue = @"";
    [password sendAction:password.action to:password.target];
    select(@"GME decoder");
    NSButton *loop = (NSButton *)control(@"always_loop_forever");
    [loop performClick:nil];
    NSTextField *fade = (NSTextField *)control(@"track_fade_out_length_secs");
    edit(fade, @"-2.75", @"1.2.3");
    fade.stringValue = @"2.75";
    [fade sendAction:fade.action to:fade.target];
    for (NSString *invalid in @[ @"-", @"", @"NaN", @"Inf", @"1e9999", @"2.75x" ]) {
        fade.stringValue = invalid;
        [fade sendAction:fade.action to:fade.target];
        check([fade.stringValue isEqual:@"2.75"], "invalid decimals preserve the last saved value");
    }

    select(@"HTTP stream");
    check([control(@"precache_buffer_size_bytes").stringValue isEqual:@"524288"],
          "numeric fields show editable numbers without grouping separators");
    NSTextField *timeout = (NSTextField *)control(@"connection_timeout_seconds");
    auto save = (NSButton *)control(@"set.connection_timeout_seconds");
    edit(timeout, @"22", @"7.5");
    edit(timeout, @"22", @"-1");
    edit(timeout, @"22", @"1,200");
    timeout.stringValue = @"22";
    [save performClick:nil];
    for (NSString *invalid in @[ @"", @"0", @"7.5", @"12abc", @" 13", @"9999999999999999999999" ]) {
        timeout.stringValue = invalid;
        [save performClick:nil];
        check([timeout.stringValue isEqual:@"22"], "invalid integers preserve the last saved value");
    }

    check(control(@"pluginError").stringValue.length, "invalid input shows feedback");
    NSTextField *feedback = (NSTextField *)control(@"pluginError");
    [(NSStackView *)save.target showError:@"Die Einstellungen für diese Erweiterung konnten nicht gespeichert "
                                          @"werden. Bitte überprüfen Sie die Schreibberechtigungen und versuchen "
                                          @"Sie es erneut."];
    check(showsEntireMessage(feedback), "expanded plugin errors wrap inside the panel");
    select(@"libopenmpt decoder");
    CGFloat smallHeight = NSHeight(app->settingsPanel.frame);
    check(smallHeight < largeHeight && !NSIsEmptyRect(control(@"default_artist_name").visibleRect),
          "a short form fits in a smaller panel");
    NSTextField *title = (NSTextField *)control(@"default_album_name");
    title.stringValue = @"Fallback %s";
    [title sendAction:title.action to:title.target];

    select(@"Null Output");
    check(NSHeight(app->settingsPanel.frame) < smallHeight, "no settings leaves only the empty message");
    check(!findControl(app->settingsPanel.contentView, @"default_album_name"),
          "switching to a plugin without settings clears the form");
    NSButton *enabled = (NSButton *)control(@"pluginEnabled");
    [enabled performClick:nil];
    select(@"Remote Server");
    check(!control(@"password").stringValue.length, "server password can be cleared");
    check(!NSIsEmptyRect(control(@"websocket_server_port").visibleRect), "switching resets scrolling");
    select(@"GME decoder");
    check(((NSButton *)control(@"always_loop_forever")).state == NSControlStateValueOn &&
              [control(@"track_fade_out_length_secs").stringValue isEqual:@"2.75"],
          "checkbox and decimal edits survive a schema reload");
    select(@"HTTP stream");
    check([control(@"connection_timeout_seconds").stringValue isEqual:@"22"], "integer edit persisted");
    select(@"libopenmpt decoder");
    check([control(@"default_album_name").stringValue isEqual:@"Fallback %s"], "text edit persisted");
    title = (NSTextField *)control(@"default_album_name");
    title.stringValue = @"";
    [title sendAction:title.action to:title.target];
    check([title.stringValue isEqual:@"Fallback %s"], "blank edits restore the previous required value");
    [app plugins:nil];
    picker = (NSPopUpButton *)control(@"pluginPicker");
    select(@"libopenmpt decoder");
    check([control(@"default_album_name").stringValue isEqual:@"Fallback %s"], "rejected edit was not saved");
    select(@"Null Output");
    enabled = (NSButton *)control(@"pluginEnabled");
    check(enabled.state == NSControlStateValueOff, "enablement persists by filename when reopening");
    [enabled performClick:nil];
}

static void waitFor(Browser *app, const char *what, bool (^ready)(void)) {
    if (ready()) {
        return;
    }
    /* a timer can finish an animation without making `runMode:beforeDate:`
    return. check after the run loop processes events, just before it sleeps. */
    fprintf(stderr, "waiting for %s (status %s, %ld tracks)\n", what, app->status.stringValue.UTF8String,
            app->tracks.numberOfRows);
    const auto loop = CFRunLoopGetMain();
    __block bool completed = false;
    auto observer = CFRunLoopObserverCreateWithHandler(nullptr, kCFRunLoopBeforeWaiting, true, 0,
        ^(CFRunLoopObserverRef, CFRunLoopActivity) {
            @autoreleasepool {
                if (ready()) {
                    completed = true;
                    CFRunLoopStop(loop);
                }
            }
        });
    CFRunLoopAddObserver(loop, observer, kCFRunLoopDefaultMode);
    /* dismissing a panel can also stop the current run loop. */
    while (!completed) {
        CFRunLoopRun();
    }
    CFRunLoopObserverInvalidate(observer);
    CFRelease(observer);
}
static bool rowHasColor(NSTableView *table, NSInteger row, NSString *key, NSInteger x);

static bool dropRows(Browser *app, NSTableView *source, NSIndexSet *indexes, NSTableView *target,
                     NSInteger row) {
    auto writer = [app tableView:source pasteboardWriterForRow:indexes.firstIndex];
    if (!writer) {
        return false;
    }
    TestDrop *drop = [TestDrop new];
    drop.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
    check([drop.draggingPasteboard writeObjects:@[ writer ]], "write drag payload");
    [app tableView:source
         draggingSession:(NSDraggingSession *)drop
        willBeginAtPoint:NSZeroPoint
           forRowIndexes:indexes];
    bool queueTarget = target == app->sidebar && row == appkit::queueRow;
    if (queueTarget) {
        auto operation = [app tableView:target
                           validateDrop:(id<NSDraggingInfo>)drop
                            proposedRow:row
                  proposedDropOperation:NSTableViewDropOn];
        check(rowHasColor(target, row, @"accent", 0) == (operation == NSDragOperationCopy),
              "Now Playing highlights only for an accepted drag");
    }
    BOOL accepted = [app tableView:target
                        acceptDrop:(id<NSDraggingInfo>)drop
                               row:row
                     dropOperation:target == app->tracks ? NSTableViewDropAbove : NSTableViewDropOn];
    [app tableView:source
        draggingSession:(NSDraggingSession *)drop
           endedAtPoint:NSZeroPoint
              operation:NSDragOperationNone];
    [drop.draggingPasteboard releaseGlobally];
    if (queueTarget) {
        check(!rowHasColor(target, row, @"accent", 0), "the Now Playing drop highlight clears at drag end");
    }
    return accepted;
}

static NSString *trackCell(Browser *app, NSString *column, NSInteger row) {
    return [app tableView:app->tracks
        objectValueForTableColumn:[app->tracks tableColumnWithIdentifier:column]
                              row:row];
}

static void clearQueue(Browser *app) {
    [app menuNeedsUpdate:app->sidebar.menu];
    NSMenuItem *clear = [app->sidebar.menu itemWithTitle:@"Clear Queue"];
    check(clear && [NSApp sendAction:clear.action to:clear.target from:clear], "clear queue from the sidebar");
    waitFor(app, "clearing the queue empties the list", ^bool {
        return !app->rows.count;
    });
}

static void captureWindow(NSWindow *window, const char *path, bool interactive) {
    if (path && !interactive) {
        NSView *view = window.contentView;
        NSBitmapImageRep *bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
        [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
        NSData *png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        check([png writeToFile:Text(path) atomically:YES], "capture background window content");
    } else if (path) {
        [window display];
        [CATransaction flush];
        NSTask *capture = [NSTask new];
        capture.executableURL = [NSURL fileURLWithPath:@"/usr/sbin/screencapture"];
        capture.arguments = @[ @"-x", @"-o", @"-l", [@(window.windowNumber) stringValue], Text(path) ];
        check([capture launchAndReturnError:nil], "launch window capture");
        [capture waitUntilExit];
        check(capture.terminationStatus == 0, "capture window");
    }
}

static bool playlistInSection(Browser *app, NSString *name, bool nested) {
    bool inPlaylists = false;
    bool found = false;
    for (const auto &row : app->sourcePaneRows) {
        if (row.kind == SourcePaneRow::Heading && row.index == appkit::playlistHeading) {
            inPlaylists = true;
        }
        if (row.kind == SourcePaneRow::Playlist && [row.title isEqual:name] && row.indented == nested) {
            if (found || inPlaylists == nested) {
                return false;
            }
            found = true;
        }
    }
    return found;
}

static void checkSmartPlaylists(Browser *app, bool interactive) {
    using P = api::Predicate;
    auto queueBefore = app->playback->Queue();
    auto sheet = ^{
        return app->window.attachedSheet;
    };
    auto control = ^NSControl *(NSString *key) {
        auto field = findControl(sheet().contentView, key);
        check(field != nil, key.UTF8String);
        return field;
    };
    auto click = ^(NSString *key) {
        [(NSButton *)control(key) performClick:nil];
        [sheet() layoutIfNeeded];
    };
    auto type = ^(NSString *key, NSString *value) {
        NSTextField *input = (NSTextField *)control(key);
        input.stringValue = value;
        [input.delegate
            controlTextDidChange:[NSNotification notificationWithName:NSControlTextDidChangeNotification
                                                               object:input]];
    };
    auto choose = ^(NSString *key, NSInteger tag) {
        NSPopUpButton *popup = (NSPopUpButton *)control(key);
        check([popup selectItemWithTag:tag], "available schema choice");
        [NSApp sendAction:popup.action to:popup.target from:popup];
    };
    auto matches = ^(NSString *prefix) {
        waitFor(app, prefix.UTF8String, ^bool {
            return sheet() && [control(@"smartMessage").stringValue hasPrefix:prefix];
        });
    };
    auto closed = ^{
        waitFor(app, "smart editor dismissed", ^bool {
            return !sheet() && !app->smartEditor;
        });
    };
    auto created = ^(NSString *title, size_t count) {
        waitFor(app, title.UTF8String, ^bool {
            auto selected = [app selectedPlaylist];
            return !sheet() && !app->editing && selected && selected->name == title.UTF8String &&
                   !app->rows.pending && app->rows.list && app->rows.count == count;
        });
    };
    auto menu = [app creationMenu:app->sidebar.globalPlaylistAdd];
    check(menu.numberOfItems == 2 && menu.itemArray.lastObject.action == @selector(newSmartPlaylist:),
          "plus offers inline creation and smart playlist builder");
    __block BOOL populated = NO;
    auto *center = NSNotificationCenter.defaultCenter;
    id observer = [center addObserverForName:NSWindowWillBeginSheetNotification object:app->window queue:nil
        usingBlock:^(NSNotification *) {
            auto *body = app->smartEditor.window.contentView;
            auto *order = (NSPopUpButton *)findControl(body, @"smartOrder");
            populated = order.enabled && order.numberOfItems && findControl(body, @"smartName").enabled;
        }];
    [app newSmartPlaylist:menu.itemArray.lastObject];
    matches(@"150 tracks match");
    [center removeObserver:observer];
    check(populated, "the local smart editor presents populated fields on its first frame");

    /* exercise the actual layout with longer translations, including the space
    AppKit needs for the checkbox and button bezels. */
    auto checkTitle = ^(NSString *key, NSString *title, NSString *next) {
        NSButton *button = (NSButton *)control(key);
        NSString *original = button.title;
        button.title = title;
        button.superview.needsLayout = YES;
        [sheet() layoutIfNeeded];
        NSRect frame = [button convertRect:button.bounds toView:nil];
        NSControl *neighbor = control(next);
        NSRect adjacent = [neighbor convertRect:neighbor.bounds toView:nil];
        check(NSWidth(frame) >= button.intrinsicContentSize.width && NSMaxX(frame) <= NSMinX(adjacent) &&
                  NSContainsRect(sheet().contentView.bounds, adjacent),
              "translated smart playlist controls fit without overlapping their neighbors");
        button.title = original;
        button.superview.needsLayout = YES;
        [sheet() layoutIfNeeded];
    };
    checkTitle(@"smartLimited", @"Anzahl begrenzen auf", @"smartLimit");
    checkTitle(@"smartCancel", @"Änderungen verwerfen", @"smartSave");
    checkTitle(@"addRule", @"+ Regel hinzufügen", @"addGroup");
    auto rightEdge = ^CGFloat(NSString *key) {
        NSControl *view = control(key);
        return NSMaxX([view convertRect:view.bounds toView:nil]);
    };
    check(std::abs(rightEdge(@"smartSave") - rightEdge(@"smartOwner")) < 2,
          "a short match count leaves the action buttons at the trailing edge");

    NSTextField *status = (NSTextField *)control(@"smartMessage");
    [app->smartEditor status:@"Diese Wiedergabeliste wurde an anderer Stelle geändert. Laden Sie die "
                              @"gespeicherten Regeln erneut, um den aktuellen Entwurf zu verwerfen und "
                              @"mit der neuesten Version der Wiedergabeliste fortzufahren."
                        error:YES];
    check(showsEntireMessage(status) &&
              NSMaxY([status convertRect:status.bounds toView:nil]) <=
                  NSMinY([control(@"rules") convertRect:control(@"rules").bounds toView:nil]),
          "expanded smart playlist errors fit below the rule editor");

    type(@"smartName", @"Draft");
    click(@"addGroup");
    NSTableView *table = (NSTableView *)control(@"rules");
    auto row = ^NSView *(NSInteger index) {
        auto view = [table viewAtColumn:0 row:index makeIfNecessary:YES];
        check(view != nil, "native rule view");
        return view;
    };
    check(table.numberOfRows == 2 && !control(@"smartSave").enabled, "new nested test requires text");
    [(NSButton *)findControl(row(1), @"removeRule") performClick:nil];
    check(table.numberOfRows == 1 && !control(@"smartSave").enabled &&
              [control(@"smartMessage").stringValue containsString:@"empty group"],
          "empty subgroup is incomplete");
    [(NSButton *)findControl(row(0), @"removeRule") performClick:nil];
    check(table.numberOfRows == 0 && control(@"smartSave").enabled,
          "removing the last rule restores all tracks");
    click(@"smartLimited");
    for (NSString *invalid in @[ @"", @"0", @"3.2", @"999999999999999999999" ]) {
        type(@"smartLimit", invalid);
        check(!control(@"smartSave").enabled, "invalid limit blocks Save");
    }
    type(@"smartLimit", @"2");
    type(@"smartLimit", @"4");
    matches(@"4 tracks match");
    click(@"addRule");
    NSTextField *value = (NSTextField *)findControl(row(0), @"value");
    NSPopUpButton *comparison = (NSPopUpButton *)findControl(row(0), @"test");
    [comparison addItemWithTitle:@"stimmt vollständig überein mit"];
    row(0).needsLayout = YES;
    [sheet() layoutIfNeeded];
    check(NSWidth(comparison.frame) >= comparison.intrinsicContentSize.width &&
              NSMaxX(comparison.frame) <= NSMinX(value.frame) && NSWidth(value.frame) > 0,
          "an unselected translated comparison fits beside the editable value");
    NSButton *negation = (NSButton *)findControl(row(0), @"negate");
    NSString *originalNegation = negation.title;
    negation.title = @"Bedingung ausschließen";
    [comparison addItemWithTitle:@"stimmt nicht mit dem angegebenen Vergleichswert überein"];
    row(0).needsLayout = YES;
    [sheet() layoutIfNeeded];
    waitFor(app, "the rule column grows to include the remove button", ^bool {
        return NSContainsRect(row(0).bounds, findControl(row(0), @"removeRule").frame);
    });
    NSRect removeFrame = findControl(row(0), @"removeRule").frame;
    check(NSWidth(value.frame) >= 90 && NSMaxX(value.frame) < NSMinX(removeFrame) &&
              NSWidth(table.bounds) > NSWidth(table.visibleRect),
          "expanded rule controls leave room to enter a value");
    negation.title = originalNegation;
    [comparison removeItemAtIndex:comparison.numberOfItems - 1];
    [comparison removeItemAtIndex:comparison.numberOfItems - 1];
    row(0).needsLayout = YES;

    check([sheet() makeFirstResponder:value] && value.currentEditor, "keyboard focus enters value");
    [value.currentEditor insertText:@"sample"];
    NSResponder *responder = sheet().firstResponder;
    click(@"addRule");
    check(sheet().firstResponder == responder && value.currentEditor == responder,
          "adding a sibling preserves input focus");
    NSPopUpButton *field = (NSPopUpButton *)findControl(row(1), @"field");
    [field.menu.delegate menuNeedsUpdate:field.menu];
    [field selectItemWithTitle:@"Duration"];
    [NSApp sendAction:field.action to:field.target from:field];
    [sheet() layoutIfNeeded];
    NSControl *units = findControl(row(1), @"ruleUnit");
    check([units.stringValue isEqual:@"seconds"] && !units.hidden &&
              NSWidth([units alignmentRectForFrame:units.frame]) >= units.intrinsicContentSize.width,
          "expanded rule units include the text field insets");
    [field.menu.delegate menuNeedsUpdate:field.menu];
    [field selectItemWithTitle:@"Play Count"];
    [NSApp sendAction:field.action to:field.target from:field];
    auto number = (NSTextField *)findControl(row(1), @"value");
    check(!number.stringValue.length && !control(@"smartSave").enabled, "empty play count is not zero");
    number.stringValue = @"0";
    [number.delegate
        controlTextDidChange:[NSNotification notificationWithName:NSControlTextDidChangeNotification
                                                           object:number]];
    check(control(@"smartSave").enabled, "explicit zero is a valid play count");
    click(@"smartCancel");
    closed();

    auto query = smart::test::NestedQuery();
    mc_playlist_create_options options = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
    options.name = "Smart fixture";
    int64_t identity = 0;
    app->library->CreateSmartPlaylist(*app->core, options, query,
                                      [&identity](mc_result result, int64_t id, std::string_view) {
                                          check(result == MC_OK, "create shared definition");
                                          identity = id;
                                      });
    auto readyID = &identity;
    waitFor(app, "smart fixture created", ^bool {
        return *readyID != 0;
    });
    [app openSavedPlaylist:identity owner:std::nullopt];
    created(@"Smart fixture", 5);
    check([app selectedPlaylist]->kind == MC_PLAYLIST_SMART && app->rows.list->PlaylistTrackId(0) == 0,
          "computed result has no occurrences");
    check([app->sourcePaneRows[app->sidebar.selectedRow].icon isEqual:@"lightbulb"], "smart sidebar icon");
    [app->tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
    auto smartRow = app->sidebar.selectedRow;
    TestDrop *drop = [TestDrop new];
    drop.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
    auto writer = [app tableView:app->tracks pasteboardWriterForRow:1];
    check(writer && [drop.draggingPasteboard writeObjects:@[ writer ]], "smart results can be dragged");
    app->internalDrag = YES;
    app->dragRows = @[ @1 ];
    auto rejects = [&](NSTableView *view, NSInteger index) {
        check([app tableView:view
                           validateDrop:(id<NSDraggingInfo>)drop
                            proposedRow:index
                  proposedDropOperation:NSTableViewDropOn] == NSDragOperationNone &&
                  ![app tableView:view
                         acceptDrop:(id<NSDraggingInfo>)drop
                                row:index
                      dropOperation:NSTableViewDropOn],
              "cannot mutate smart membership");
    };
    app->dragCategory = -1;
    rejects(app->tracks, 0);
    rejects(app->sidebar, smartRow);
    app->dragCategory = 0;
    rejects(app->sidebar, smartRow);
    app->internalDrag = NO;
    app->dragCategory = -1;
    [drop.draggingPasteboard releaseGlobally];
    [app removeRows:nil];
    check(!app->editing && app->rows.count == 5, "keyboard removal is blocked");
    [app refreshTracks];
    waitFor(app, "restore selected smart track without selecting every zero occurrence", ^bool {
        return !app->rows.pending && app->tracks.selectedRowIndexes.count == 1 && app->tracks.selectedRow == 1;
    });
    [app editRules:nil];
    matches(@"5 tracks match");
    NSTableView *loaded = (NSTableView *)control(@"rules");
    check(loaded.numberOfRows == 5, "all, any, excluded custom tag, rating and date restored");
    check(loaded.rowHeight <= 31 && NSHeight(loaded.visibleRect) >= loaded.rowHeight * 8,
          "compact editor fits eight full rules");
    auto loadedRow = ^NSView *(NSInteger index) {
        return [loaded viewAtColumn:0 row:index makeIfNecessary:YES];
    };
    check(NSWidth(loadedRow(0).frame) >= NSWidth(loaded.visibleRect) - 1 &&
              NSContainsRect(loadedRow(4).bounds, findControl(loadedRow(4), @"date").frame),
          "first paint fills the rule viewport and keeps the date picker inside it");
    NSPopUpButton *tag = (NSPopUpButton *)findControl(loadedRow(0), @"field");
    check([tag.title isEqual:@"tag:MissingKey"] && tag.numberOfItems == 1,
          "lazy field menu keeps undiscovered key");
    CGFloat tagWidth = NSWidth(tag.frame);
    [tag.menu.delegate menuNeedsUpdate:tag.menu];
    [tag addItemWithTitle:@"tag:Another much longer name from this library"];
    loadedRow(0).needsLayout = YES;
    [sheet() layoutIfNeeded];
    check(NSWidth(tag.frame) == tagWidth, "opening the tag menu keeps the selected field and value in place");
    [tag removeItemAtIndex:tag.numberOfItems - 1];
    check(tag.numberOfItems > 1 && [tag.title isEqual:@"tag:MissingKey"], "field discovery keeps absent tag");
    NSButton *leafNot = (NSButton *)findControl(loadedRow(0), @"negate");
    NSButton *groupNot = (NSButton *)findControl(loadedRow(1), @"negate");
    check([leafNot.title isEqual:@"Not"] && [groupNot.title isEqual:@"Not"] &&
              [groupNot.accessibilityLabel isEqual:@"Not"],
          "rules and groups use the same Not checkbox");
    NSControl *nestedNot = findControl(loadedRow(2), @"negate");
    check(NSMaxX(leafNot.frame) < NSMinX(tag.frame) &&
              NSMaxX(groupNot.frame) < NSMinX(findControl(loadedRow(1), @"groupMode").frame) &&
              NSMinX(leafNot.frame) == NSMinX(groupNot.frame) &&
              NSMinX(nestedNot.frame) == NSMinX(leafNot.frame) &&
              NSMinX(findControl(loadedRow(2), @"field").frame) > NSMinX(tag.frame),
          "Not stays in the first column while nested fields indent");
    check(leafNot.state == NSControlStateValueOn &&
              ((NSPopUpButton *)findControl(loadedRow(1), @"groupMode")).selectedTag == MC_PRED_ANY &&
              ((NSPopUpButton *)findControl(loadedRow(2), @"rating")).selectedTag == 0 &&
              ((NSDatePicker *)findControl(loadedRow(4), @"date")).dateValue.timeIntervalSince1970 ==
                  2000000001,
          "controls preserve exclusions, unrated and second precision");
    type(@"smartName", @"Smart source");
    type(@"smartLimit", @"3");
    choose(@"smartOwner", 0);
    matches(@"3 tracks match");
    click(@"smartRefresh");
    matches(@"3 tracks match");
    check([control(@"smartName").stringValue isEqual:@"Smart source"] && control(@"smartSave").enabled,
          "refresh preserves edits");
    [sheet() layoutIfNeeded];
    /* macOS composites attached sheets into their parent for window captures. */
    captureWindow(interactive ? app->window : sheet(), getenv("APPKIT_SMART_PNG"), interactive);
    click(@"smartSave");
    created(@"Smart source", 3);
    check(app->source == 0 && app->playlist == identity && [app selectedPlaylist]->sourceId == 0,
          "saving selects the new owner and original playlist ID");
    auto read = [&] {
        std::optional<api::SmartPlaylistDefinition> result;
        app->library->ReadSmartPlaylistDefinition(
            *app->core, identity, [&](mc_result r, api::SmartPlaylistDefinition value, std::string_view) {
                check(r == MC_OK, "read saved definition");
                result = std::move(value);
            });
        auto ready = &result;
        waitFor(app, "read definition", ^bool {
            return ready->has_value();
        });
        return std::move(*result);
    };
    auto saved = read();
    check(saved.query.order == query.order && saved.query.maxTracks == 3 &&
              saved.query.predicate.children[0].children[0].field == "tag:MissingKey" &&
              saved.query.predicate.children[2].number == 2000000001,
          "stored query round trip");
    auto snapshots = std::vector<int64_t>{app->rows.list->Id(0), app->rows.list->Id(1), app->rows.list->Id(2)};
    [app saveFixedCopy:nil];
    check(sheet() != nil, "copy asks for a name");
    [app refreshTracks];
    [app->window endSheet:sheet() returnCode:NSAlertFirstButtonReturn];
    waitFor(app, "discard copy after result replacement", ^bool {
        return !sheet() && !app->rows.pending;
    });
    check(!app->editing && app->playlist == identity, "a replacement result is never copied");
    [app saveFixedCopy:nil];
    [app->window endSheet:sheet() returnCode:NSAlertFirstButtonReturn];
    created(@"Smart source Copy", 3);
    auto fixed = app->playlist;
    check([app manualPlaylist], "copy is manual");
    waitFor(app, "all tracks lists the source smart playlist alongside its global copy", ^bool {
        return !app->source && playlistInSection(app, @"Smart source", false) &&
               playlistInSection(app, @"Smart source Copy", false);
    });
    [app openSavedPlaylist:identity owner:0];
    created(@"Smart source", 3);
    [app editRules:nil];
    matches(@"3 tracks match");
    type(@"smartName", @"Keep my unsaved title");
    options.name = "Updated remotely";
    query.maxTracks = 1;
    bool updated = false;
    app->library->UpdateSmartPlaylist(*app->core, identity, saved.revision, options, query,
                                      [&](mc_result r, int64_t, std::string_view) {
                                          check(r == MC_OK, "second writer");
                                          updated = true;
                                      });
    auto done = &updated;
    waitFor(app, "concurrent update completes", ^bool {
        return *done;
    });
    click(@"smartSave");
    matches(@"This playlist changed");
    check([control(@"smartName").stringValue isEqual:@"Keep my unsaved title"] &&
              !control(@"smartSave").enabled,
          "stale write keeps draft and requires reload");
    click(@"smartRefresh");
    matches(@"1 track matches");
    check([control(@"smartName").stringValue isEqual:@"Updated remotely"], "reload reads new revision");
    click(@"smartCancel");
    closed();
    [app openSavedPlaylist:fixed owner:std::nullopt];
    created(@"Smart source Copy", 3);
    for (size_t i = 0; i < snapshots.size(); ++i) {
        check(app->rows.list->Id(i) == snapshots[i], "fixed copy retains the original order and membership");
    }
    [app openSavedPlaylist:identity owner:std::nullopt];
    created(@"Updated remotely", 1);
    auto track = app->rows.list->Id(0);
    NSInteger destination = -1;
    for (NSInteger i = 0; i < app->sidebar.numberOfRows; ++i) {
        NSInteger index = [app playlistIndexAtRow:i];
        if (index >= 0 && app->playlists.at(index).id == fixed) {
            destination = i;
            break;
        }
    }
    check(app->sidebar.selectedRow >= 0 && app->sidebar.selectedRow < destination,
          "the renamed smart playlist sorts above its alphabetically earlier manual copy");
    drop.draggingPasteboard = [NSPasteboard pasteboardWithUniqueName];
    check([drop.draggingPasteboard writeObjects:@[ [app tableView:app->tracks pasteboardWriterForRow:0] ]],
          "drag the computed track");
    app->internalDrag = YES;
    app->dragRows = @[ @0 ];
    check(destination >= 0 && [app tableView:app->sidebar
                                     acceptDrop:(id<NSDraggingInfo>)drop
                                            row:destination
                                  dropOperation:NSTableViewDropOn],
          "drop smart result onto a manual playlist");
    app->internalDrag = NO;
    [drop.draggingPasteboard releaseGlobally];
    waitFor(app, "append computed row", ^bool {
        return !app->editing;
    });
    [app openSavedPlaylist:fixed owner:std::nullopt];
    created(@"Smart source Copy", 4);
    check(app->rows.list->Id(3) == track, "manual playlist gains the dragged track");
    auto queueAfter = app->playback->Queue();
    check(queueBefore.has_value() == queueAfter.has_value() &&
              (!queueBefore || queueBefore->SameEntries(*queueAfter)),
          "editing does not replace playback");
    [app newSmartPlaylist:nil];
    [app->smartEditor cancelOperation:nil];
    closed();
    [app newSmartPlaylist:nil];
    matches(@"150 tracks match");
    type(@"smartName", @"Long rules");
    [control(@"smartLimited") performClick:nil];
    type(@"smartLimit", @"1");
    click(@"smartSave");
    created(@"Long rules", 1);
    int64_t longId = app->playlist;
    auto longQuery = api::TrackPredicateQuery{P::AllOf(std::vector<P>(100, P::AtLeast("rating", 0)))};
    options.name = "Long rules";
    bool stored = false;
    auto submitted = &stored;
    app->library->ReadSmartPlaylistDefinition(
        *app->core, longId, [&](mc_result r, api::SmartPlaylistDefinition value, std::string_view) {
            check(r == MC_OK && value.query.predicate.op == MC_PRED_MATCH_ALL, "create an unfiltered playlist");
            app->library->UpdateSmartPlaylist(*app->core, longId, value.revision, options, longQuery,
                                              [&](mc_result status, int64_t, std::string_view) {
                                                  check(status == MC_OK, "write long rule list");
                                                  stored = true;
                                              });
        });
    waitFor(app, "long query saved", ^bool {
        return *submitted;
    });
    [app editRules:nil];
    matches(@"150 tracks match");
    auto list = (NSTableView *)control(@"rules");
    check(list.numberOfRows == 100 && ![list viewAtColumn:0 row:99 makeIfNecessary:NO],
          "first paint creates only visible rows");
    NSControl *root = control(@"addRule");
    auto top = [root convertRect:root.bounds toView:nil];
    [list scrollRowToVisible:99];
    [list layoutSubtreeIfNeeded];
    auto last = [list viewAtColumn:0 row:99 makeIfNecessary:YES];
    check(findControl(last, @"rating").accessibilityLabel.length &&
              NSEqualRects(top, [root convertRect:root.bounds toView:nil]) && ![root isDescendantOf:list],
          "pinned root, reusable native controls and accessible labels after scrolling");
    click(@"smartCancel");
    closed();

    auto directory = api::ReadPath(MC_PATH_DATA) + "/read-only-test";
    api::Library::OpenLocal(*app->core, directory, api::LibraryAccess::ReadWrite);
    [app displayLibrary:api::Library::OpenLocal(*app->core, directory, api::LibraryAccess::ReadOnly)];
    check(![app canWritePlaylists] && ![app canEditSmartPlaylists] && !app->sidebar.globalPlaylistAdd.enabled,
          "read-only view suppresses playlist mutations");
    [app newSmartPlaylist:nil];
    check(!sheet(), "read-only creation blocked even by a direct command");
    [app displayLibrary:app->core->GetLibrary()];
    waitFor(app, "local library restored", ^bool {
        return !app->rows.pending && !app->playlists.empty();
    });
}

static bool matchesColor(NSColor *actual, NSColor *expected) {
    actual = [actual colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    expected = [expected colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    return actual && expected && std::abs(actual.redComponent - expected.redComponent) < .02 &&
           std::abs(actual.greenComponent - expected.greenComponent) < .02 &&
           std::abs(actual.blueComponent - expected.blueComponent) < .02;
}

static NSBitmapImageRep *render(NSView *view, NSRect rect, void (^draw)(void)) {
    NSBitmapImageRep *bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil
                                                                       pixelsWide:NSWidth(rect)
                                                                       pixelsHigh:NSHeight(rect)
                                                                    bitsPerSample:8
                                                                  samplesPerPixel:4
                                                                         hasAlpha:YES
                                                                         isPlanar:NO
                                                                   colorSpaceName:NSCalibratedRGBColorSpace
                                                                      bytesPerRow:0
                                                                     bitsPerPixel:0];
    [view.effectiveAppearance performAsCurrentDrawingAppearance:^{
        [NSGraphicsContext saveGraphicsState];
        NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap];
        NSAffineTransform *transform = [NSAffineTransform transform];
        [transform translateXBy:0 yBy:-NSMinY(rect)];
        [transform concat];
        draw();
        [NSGraphicsContext restoreGraphicsState];
    }];
    return bitmap;
}

static bool rowHasColor(NSTableView *table, NSInteger row, NSString *key, NSInteger x = 4) {
    NSRect rect = [table rectOfRow:row];
    __block NSColor *expected;
    NSBitmapImageRep *bitmap = render(table, rect, ^{
        [table drawRow:row clipRect:rect];
        expected = [ThemeColor(key) colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    });
    return matchesColor([bitmap colorAtX:x y:bitmap.pixelsHigh / 2], expected);
}

static NSDictionary *placeholderWidths(NSTableView *table, NSInteger index) {
    NSRect rect = [table rectOfRow:index];
    NSBitmapImageRep *bitmap = render(table, rect, ^{
        [table drawRow:index clipRect:rect];
    });
    NSInteger y = bitmap.pixelsHigh / 2;
    NSColor *background = [bitmap colorAtX:0 y:y];
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    for (NSInteger i = 0; i < table.numberOfColumns; ++i) {
        NSTableColumn *column = table.tableColumns[i];
        if (column.hidden || [column.identifier isEqual:@"Library"]) {
            continue;
        }
        NSRect cell = [table frameOfCellAtColumn:i row:index];
        NSInteger width = 0;
        for (NSInteger x = NSMinX(cell); x < NSMaxX(cell); ++x) {
            if (!matchesColor([bitmap colorAtX:x y:y], background)) {
                ++width;
            }
        }
        check(width > 5 && width < NSWidth(cell), "each placeholder fits its metadata column");
        result[column.identifier] = @(width);
    }
    return result;
}

static void checkDisconnectedRow(TestBrowser *test, NSInteger index) {
    Browser *app = test;
    auto disconnected = placeholderWidths(app->tracks, index);
    test.loadingRows = YES;
    auto loading = placeholderWidths(app->tracks, index);
    test.loadingRows = NO;
    check([disconnected isEqual:loading], "disconnected metadata uses the same pills as loading rows");
}

static void checkLoadingRows(TestBrowser *test) {
    Browser *app = test;
    NSTableView *table = app->tracks;
    test.loadingRows = YES;
    auto first = placeholderWidths(table, 0);
    auto next = placeholderWidths(table, 1);
    for (NSString *key in @[ @"Title", @"Album", @"Genre", @"Artist" ]) {
        check(![first[key] isEqual:next[key]], "loading text widths vary with row index");
    }
    for (NSString *key in @[ @"#", @"Time", @"Rating" ]) {
        check([first[key] isEqual:next[key]], "number, duration and rating widths stay fixed");
    }
    check([first isEqual:placeholderWidths(table, 0)], "repainting a loading row keeps its widths stable");
    test.loadingRows = NO;
}

static NSSegmentedControl *libraryTabs(Browser *app) {
    return (NSSegmentedControl *)findControl(app->libraryBar, @"libraryTabs");
}

static NSButton *toolbarButton(Browser *app, NSString *identifier) {
    return (NSButton *)findControl(app->libraryBar, identifier);
}

static void checkLibraryTabs(Browser *app) {
    NSView *bar = app->libraryBar.superview;
    NSSegmentedControl *tabs = libraryTabs(app);
    [app->window layoutIfNeeded];
    NSButton *add = toolbarButton(app, @"addTab");
    check(!toolbarButton(app, @"connectionsButton") && add.action == @selector(addLibrary:) &&
              [add.toolTip isEqual:@"Add library"] && [add.accessibilityLabel isEqual:add.toolTip],
          "the tab strip opens the library menu and replaces the toolbar shortcut");
    check([tabs imageForSegment:1] == ThemeIcon(@"network-server") &&
              [tabs imageForSegment:0] == ThemeIcon(@"computer"),
          "remote tabs and Local retain their distinct icons");
    check(toolbarButton(app, @"previousTabPage").hidden && toolbarButton(app, @"nextTabPage").hidden &&
              NSMinX([add convertRect:add.bounds
                               toView:bar]) == NSMaxX([tabs convertRect:tabs.bounds toView:bar]) + 3,
          "only the add button follows the tabs when they fit");
    NSRect frame = [tabs convertRect:tabs.bounds toView:bar];
    constexpr CGFloat halfTab = 65;
    CGFloat local = NSMidX(frame) - halfTab;
    CGFloat remote = NSMidX(frame) + halfTab;
    for (NSInteger selected : {1, 0}) {
        tabs.selectedSegment = selected;
        NSBitmapImageRep *bitmap = [bar bitmapImageRepForCachingDisplayInRect:bar.bounds];
        [bar cacheDisplayInRect:bar.bounds toBitmapImageRep:bitmap];
        auto pixel = [&](CGFloat x, CGFloat fromPage) {
            NSInteger offset = fromPage * bitmap.pixelsHigh / NSHeight(bar.bounds);
            NSInteger y = app->libraryBar.dockedAtBottom ? offset : bitmap.pixelsHigh - 1 - offset;
            return [bitmap colorAtX:x * bitmap.pixelsWide / NSWidth(bar.bounds) y:y];
        };
        NSColor *page = pixel(NSMidX(bar.bounds), 2);
        NSColor *edge = pixel(NSMidX(bar.bounds), 4);
        check(![page isEqual:edge] && [pixel(selected ? remote : local, 4) isEqual:page] &&
                  [pixel(selected ? local : remote, 4) isEqual:edge],
              "only the selected library tab opens into the page across the toolbar divider");
        CGFloat center = selected ? remote : local;
        CGFloat cap = app->libraryBar.dockedAtBottom ? NSHeight(bar.bounds) - NSMinY(frame) : NSMaxY(frame);
        check([pixel(center, cap - 1) isEqual:edge] &&
                  [pixel(center - halfTab + 1, NSMidY(frame)) isEqual:edge],
              "the active tab uses a continuous outline around the cap, sides and divider");
    }
}

static void checkTransportButton(Browser *app, BOOL glass) {
    NSButton *button = app->shuffleButton;
    auto paint = [&] {
        return render(button, button.bounds, ^{
            appkit::ControlStyle::current().drawButton(button, NO);
        });
    };
    button.state = NSControlStateValueOn;
    NSBitmapImageRep *active = paint();
    [button highlight:YES];
    NSBitmapImageRep *pressed = paint();
    [button highlight:NO];
    button.state = NSControlStateValueOff;
    NSBitmapImageRep *idle = paint();
    auto fill = [](NSBitmapImageRep *bitmap) { return [bitmap colorAtX:5 y:bitmap.pixelsHigh / 2]; };
    [button.effectiveAppearance performAsCurrentDrawingAppearance:^{
        if (glass) {
            check(std::abs(fill(active).alphaComponent - 0.15) < 0.01 && fill(idle).alphaComponent == 0,
                  "active glass buttons keep a subtle tint after release");
        } else {
            check(matchesColor(fill(active), ThemeColor(@"controlPressed")) &&
                      matchesColor(fill(idle), ThemeColor(@"control")),
                  "active buttons use the pressed control color without an accent fill");
        }
    }];
    check(matchesColor(fill(active), fill(pressed)), "pressing an active button keeps its background");
    NSInteger changed = 0;
    for (NSInteger y = 4; y < active.pixelsHigh - 4; ++y) {
        for (NSInteger x = 9; x < active.pixelsWide - 9; ++x) {
            if (!matchesColor([active colorAtX:x y:y], [pressed colorAtX:x y:y])) {
                ++changed;
            }
        }
    }
    check(changed > 0, "only the mouse press displaces the icon");
}

static NSEvent *mouseEvent(NSView *view, NSEventType type, NSPoint point, NSInteger clicks = 1,
                           NSEventModifierFlags flags = 0) {
    return [NSEvent mouseEventWithType:type
                              location:[view convertPoint:point toView:nil]
                         modifierFlags:flags
                             timestamp:NSProcessInfo.processInfo.systemUptime
                          windowNumber:view.window.windowNumber
                               context:nil
                           eventNumber:1
                            clickCount:clicks
                              pressure:1];
}

static void click(NSView *view, NSPoint point, NSInteger clicks = 1, NSEventModifierFlags flags = 0) {
    [view.window layoutIfNeeded];
    [view.window displayIfNeeded];
    [mouseEvents insertObject:mouseEvent(view, NSEventTypeLeftMouseUp, point, clicks, flags) atIndex:0];
    [view.window sendEvent:mouseEvent(view, NSEventTypeLeftMouseDown, point, clicks, flags)];
    if (NSEvent *up = [NSApp nextEventMatchingMask:NSEventMaskLeftMouseUp
                                         untilDate:nil
                                            inMode:NSDefaultRunLoopMode
                                           dequeue:YES]) {
        [view.window sendEvent:up];
    }
}

static NSPoint tabCenter(NSSegmentedControl *tabs, NSInteger index) {
    CGFloat width = (NSWidth(tabs.bounds) - 8) / tabs.segmentCount;
    return NSMakePoint(4 + (index + 0.5) * width, NSMidY(tabs.bounds));
}

static NSString *tabHint(NSSegmentedControl *tabs, NSInteger index) {
    id<NSViewToolTipOwner> owner = (id)tabs;
    check([owner respondsToSelector:@selector(view:stringForToolTip:point:userData:)],
        "the custom tab strip supplies hover text");
    return [owner view:tabs stringForToolTip:0 point:tabCenter(tabs, index) userData:nullptr];
}

static void dragLibraryTab(Browser *app, NSInteger from, NSInteger to) {
    [app->window layoutIfNeeded];
    NSSegmentedControl *tabs = libraryTabs(app);
    [mouseEvents insertObject:mouseEvent(tabs, NSEventTypeLeftMouseUp, tabCenter(tabs, to)) atIndex:0];
    [mouseEvents insertObject:mouseEvent(tabs, NSEventTypeLeftMouseDragged, tabCenter(tabs, to)) atIndex:0];
    [tabs.window sendEvent:mouseEvent(tabs, NSEventTypeLeftMouseDown, tabCenter(tabs, from))];
}

static void dragPane(Browser *app, NSView *handle, NSPoint target, bool cancel = false, bool title = false) {
    [app->window layoutIfNeeded];
    NSWindow *source = handle.window;
    [source layoutIfNeeded];
    NSPoint screen = [app->window convertPointToScreen:[app->dockView convertPoint:target toView:nil]];
    NSPoint end = [handle convertPoint:[source convertPointFromScreen:screen] fromView:nil];
    NSPoint start = title ? [handle convertPoint:NSMakePoint(NSMidX(source.contentLayoutRect),
                                                             NSMaxY(source.contentLayoutRect) + 12)
                                        fromView:nil]
                          : NSMakePoint(NSMidX(handle.bounds), NSMidY(handle.bounds));
    NSEvent *finish = cancel ? [NSEvent keyEventWithType:NSEventTypeKeyDown
                                                      location:NSZeroPoint
                                                 modifierFlags:0
                                                     timestamp:0
                                                  windowNumber:handle.window.windowNumber
                                                       context:nil
                                                    characters:@"\x1b"
                                   charactersIgnoringModifiers:@"\x1b"
                                                     isARepeat:NO
                                                       keyCode:53]
                             : mouseEvent(handle, NSEventTypeLeftMouseUp, end);
    [mouseEvents addObject:mouseEvent(handle, NSEventTypeLeftMouseDragged, end)];
    [mouseEvents addObject:finish];
    [handle.window sendEvent:mouseEvent(handle, NSEventTypeLeftMouseDown, start)];
    check(!mouseEvents.count, "pane heading tracks the drag through release or Escape");
    [app->window layoutIfNeeded];
}

static void dragRightOf(Browser *app, NSUInteger from, NSUInteger to) {
    NSRect target = app->panes[to].enclosingScrollView.frame;
    dragPane(app, app->panes[from].headerView, NSMakePoint(NSMaxX(target) - 8, NSMidY(target)));
}

static void dragDivider(Browser *app, NSView *first, bool vertical = true) {
    DockView *split = app->dockView;
    auto edge = [&] { return vertical ? NSMaxX(first.frame) : NSMaxY(first.frame); };
    auto before = edge();
    check(split.dividerThickness == 3, "splitters use a three-point gutter on both axes");
    NSPoint start = vertical ? NSMakePoint(before + split.dividerThickness / 2, NSMidY(first.frame))
                             : NSMakePoint(NSMidX(first.frame), before + split.dividerThickness / 2);
    NSRect sample = vertical
        ? NSMakeRect(before, start.y - 2, split.dividerThickness, 4)
        : NSMakeRect(start.x - 2, before, 4, split.dividerThickness);
    NSBitmapImageRep *gap = [split bitmapImageRepForCachingDisplayInRect:sample];
    [split cacheDisplayInRect:sample toBitmapImageRep:gap];
    NSColor *background = [gap colorAtX:0 y:0];
    for (NSInteger x = 0; x < gap.pixelsWide; ++x) {
        for (NSInteger y = 0; y < gap.pixelsHigh; ++y) {
            check([background isEqual:[gap colorAtX:x y:y]], "the resize gap has no divider line");
        }
    }
    NSPoint finish = start;
    if (vertical) {
        finish.x += 28;
    } else {
        finish.y += 28;
    }
    [mouseEvents insertObject:mouseEvent(split, NSEventTypeLeftMouseUp, finish) atIndex:0];
    [mouseEvents insertObject:mouseEvent(split, NSEventTypeLeftMouseDragged, finish) atIndex:0];
    NSEvent *down = mouseEvent(split, NSEventTypeLeftMouseDown, start);
    NSView *hit = [app->root hitTest:[app->root.superview convertPoint:down.locationInWindow fromView:nil]];
    check(hit == split, "splitter owns divider hits");
    [hit mouseDown:down];
    [app->window layoutIfNeeded];
    check(std::abs(edge() - before - 28) <= 2, "drag moves divider and retains new size");
}

static void checkDockIcon() {
    /* AppKit can return a single snapshot for the running app. inspect the packaged sizes directly. */
    NSURL *url = [NSBundle.mainBundle URLForResource:@"musikcube"
                                       withExtension:@"icns"
                                        subdirectory:@"resources"];
    NSImage *icon = [[NSImage alloc] initWithContentsOfURL:url];
    for (NSInteger pixels : {16, 32, 64, 128, 256, 512, 1024}) {
        NSBitmapImageRep *bitmap = nil;
        for (NSImageRep *rep in icon.representations) {
            if (rep.pixelsWide == pixels && [rep isKindOfClass:NSBitmapImageRep.class]) {
                bitmap = (NSBitmapImageRep *)rep;
                break;
            }
        }
        check(bitmap && bitmap.pixelsHigh == pixels, "native Finder and Dock icon sizes");
        NSInteger mid = pixels / 2;
        NSInteger inset = pixels >= 256 ? pixels * 25 / 256 : pixels * 3 / 32;
        check([bitmap colorAtX:inset - 1 y:mid].alphaComponent == 0 &&
                  [bitmap colorAtX:inset y:mid].alphaComponent == 1 &&
                  [bitmap colorAtX:mid y:inset - 1].alphaComponent == 0 &&
                  [bitmap colorAtX:mid y:inset].alphaComponent == 1,
              "the CRT case starts on a whole pixel at the macOS icon margin");

        if (pixels <= 64) {
            /* the first note stem starts at the center. glow can obscure its edge at Finder sizes. */
            NSColorSpace *space = NSColorSpace.sRGBColorSpace;
            NSColor *screen = [[bitmap colorAtX:mid - 1 y:mid] colorUsingColorSpace:space];
            NSColor *stem = [[bitmap colorAtX:mid y:mid] colorUsingColorSpace:space];
            check(stem.greenComponent - screen.greenComponent > 0.65, "small CRT note stem stays distinct");
        }
        if (pixels >= 32) {
            /* average the note stem down to 64 pixels. fine stripes can disappear in the Dock. */
            NSInteger step = std::max<NSInteger>(1, pixels / 64);
            auto green = [&](NSInteger y) {
                CGFloat sum = 0;
                for (NSInteger row = y; row < y + step; ++row) {
                    NSColor *color = [bitmap colorAtX:mid + 1 y:row];
                    sum += [color colorUsingColorSpace:NSColorSpace.sRGBColorSpace].greenComponent;
                }
                return sum / step;
            };
            for (NSInteger y = mid - 3 * step; y < mid + 2 * step; y += step) {
                check(std::abs(green(y) - green(y + step)) > 0.3, "CRT scanlines stay distinct at Dock size");
            }
        }
    }
}

static void checkDocking(Browser *app) {
    NSView *tracks = app->summaryPanel.superview;
    NSView *artist = app->panes[1].enclosingScrollView;
    NSView *albums = app->panes[2].enclosingScrollView;
    NSView *handle = app->panes[1].headerView;
    NSRect original = artist.frame;
    NSPoint center = NSMakePoint(NSMidX(tracks.frame), NSMidY(tracks.frame));
    NSPoint right = NSMakePoint(center.x + 31, center.y);
    dragPane(app, handle, right, true);
    check(NSEqualRects(original, artist.frame) && !app->floating.count, "Escape cancels a targeted drop");
    dragPane(app, handle, center);
    check(NSEqualRects(original, artist.frame), "the empty center of the compass cancels the drop");
    dragPane(app, handle, right);
    check(NSMinX(artist.frame) > NSMaxX(tracks.frame) && NSMinY(artist.frame) == NSMinY(tracks.frame) &&
              NSHeight(artist.frame) == NSHeight(tracks.frame) && NSMaxY(albums.frame) < NSMinY(artist.frame),
          "the right arrow splits only Tracks, leaving Albums above");
    dragDivider(app, tracks);

    dragPane(app, handle, NSMakePoint(NSMidX(albums.frame), NSMaxY(albums.frame) - 8));
    check(NSMinY(artist.frame) > NSMaxY(albums.frame) && NSWidth(artist.frame) == NSWidth(albums.frame) &&
              NSMaxY(artist.frame) < NSMinY(tracks.frame),
          "the bottom edge stacks Artists under Albums");
    auto resizeAlbums = [&](CGFloat delta) {
        NSPoint divider = NSMakePoint(NSMidX(albums.frame),
            NSMaxY(albums.frame) + app->dockView.dividerThickness / 2);
        NSPoint end = NSMakePoint(divider.x, divider.y + delta);
        [mouseEvents addObject:mouseEvent(app->dockView, NSEventTypeLeftMouseDragged, end)];
        [mouseEvents addObject:mouseEvent(app->dockView, NSEventTypeLeftMouseUp, end)];
        [app->window sendEvent:mouseEvent(app->dockView, NSEventTypeLeftMouseDown, divider)];
        [app->window layoutIfNeeded];
    };
    resizeAlbums(NSHeight(tracks.frame));
    CGFloat minimum = NSHeight(artist.frame);
    check(minimum >= 48, "resizing a nested split keeps the heading and a row accessible");
    resizeAlbums(-6);
    check(NSHeight(artist.frame) >= minimum + 5, "the divider moves immediately away from the size limit");
    dragPane(app, handle, NSMakePoint(-40, 120), true);
    check(!app->floating.count, "Escape outside the window does not float a pane");
    dragPane(app, handle, NSMakePoint(-40, 120));
    check(app->floating.count == 1 && handle.window != app->window, "dropping outside floats Artists");
    NSPoint bottom = [app->dockView convertPoint:NSMakePoint(NSMidX(app->root.bounds), 22) fromView:app->root];
    dragPane(app, handle, bottom, false, true);
    check(!app->floating.count && NSWidth(artist.frame) == floor(NSWidth(app->dockView.bounds)) &&
              NSMinY(artist.frame) > NSMaxY(app->sideView.frame),
          "the floating title bar docks Artists along the entire bottom edge");
    dragPane(app, app->song, NSMakePoint(100, -20));
    check(app->root.arrangedSubviews[1] == app->transport && NSHeight(app->transport.frame) == 64,
          "dragging the song to the top keeps playback at its fixed height");
    auto edge = [&](BOOL lower) {
        NSPoint point = NSMakePoint(NSMidX(app->root.bounds), lower ? 20 : NSHeight(app->root.bounds) - 20);
        return [app->dockView convertPoint:point fromView:app->root];
    };
    NSView *strip = app->libraryBar.superview;
    dragPane(app, app->libraryBar, edge(YES), true);
    check(app->root.arrangedSubviews.firstObject == strip, "Escape keeps the tab bar at the top");
    dragPane(app, app->libraryBar, NSMakePoint(-40, 120));
    check(!app->floating.count && strip.window == app->window, "the tab bar stays attached outside the window");
    dragPane(app, app->libraryBar, edge(YES));
    check(app->root.arrangedSubviews.lastObject == strip && NSMinY(strip.frame) == 0 &&
              app->root.arrangedSubviews.firstObject == app->transport,
          "dragging blank space moves the entire tab bar below the library");
    dragPane(app, app->song, edge(YES));
    check(NSMinY(app->transport.frame) == NSMaxY(strip.frame) &&
              NSMinY(app->dockView.frame) == NSMaxY(app->transport.frame),
          "playback docks between the library and bottom tabs");
    dragPane(app, app->libraryBar, edge(NO));
    check(app->root.arrangedSubviews.firstObject == strip &&
              app->root.arrangedSubviews.lastObject == app->transport,
          "dragging the bar back to the top leaves playback at the bottom");
    NSRect album = albums.frame;
    NSPoint library = NSMakePoint(NSMidX(app->sidebar.bounds), app->sidebar.rowHeight / 2);
    NSView *heading = [app->sidebar hitTest:[app->sidebar convertPoint:library toView:app->sidebar.superview]];
    dragPane(app, heading, NSMakePoint(NSMinX(album) + 8, NSMidY(album)));
    check(NSMaxX(app->sideView.frame) < NSMinX(albums.frame) &&
              NSHeight(app->sideView.frame) == NSHeight(albums.frame),
          "the Library heading nests Sources inside a category split");
    [app resetLayout:nil];
}

static NSString *sidebarTitle(Browser *app, NSInteger row) {
    return [app tableView:app->sidebar objectValueForTableColumn:app->sidebar.tableColumns.firstObject row:row];
}

static void sendKey(NSWindow *window, NSString *text, NSEventModifierFlags flags, unsigned short keyCode) {
    NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                      location:NSZeroPoint
                                 modifierFlags:flags
                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                  windowNumber:window.windowNumber
                                       context:nil
                                    characters:text
                   charactersIgnoringModifiers:text
                                     isARepeat:NO
                                       keyCode:keyCode];
    if (keyCode != kVK_Escape || ![window performKeyEquivalent:event]) {
        [window sendEvent:event];
    }
}

static void typeInTable(NSTableView *table, NSString *text, NSEventModifierFlags flags = 0,
                        unsigned short keyCode = 0) {
    check([table.window makeFirstResponder:table], "table accepts focus before typing");
    sendKey(table.window, text, flags, keyCode);
}

static void checkCategoryFiltering(Browser *app) {
    NSTableView *artists = app->panes[1], *albums = app->panes[2];
    typeInTable(artists, @"Artist");
    waitFor(app, "matching artists beyond the visible page contribute to the result", ^bool {
        return app->rows.count == 149 && artists.numberOfRows == 150;
    });
    typeInTable(artists, @" ");
    typeInTable(artists, @"1");
    typeInTable(artists, @"2");
    check(app->categoryStates[1].nameFilter == "Artist 12", "typing filters the focused category");
    waitFor(app, "artist filter narrows albums and tracks", ^bool {
        return artists.numberOfRows == 11 && albums.numberOfRows == 11 && app->rows.count == 10;
    });
    typeInTable(artists, @"3");
    typeInTable(artists, @"e\u0301");
    waitFor(app, "the latest filter with no matches empties every result", ^bool {
        return artists.numberOfRows == 1 && albums.numberOfRows == 1 && !app->rows.count;
    });
    typeInTable(artists, @"\x7f");
    waitFor(app, "backspace restores just the matching artist", ^bool {
        return artists.numberOfRows == 2 && app->rows.count == 1;
    });
    typeInTable(albums, @"Album 12");
    typeInTable(artists, @"\e");
    waitFor(app, "Escape clears only the focused filter", ^bool {
        return app->categoryStates[1].nameFilter.empty() && app->categoryStates[2].nameFilter == "Album 12" &&
               artists.numberOfRows == 11 && app->rows.count == 10;
    });
    [artists selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
    waitFor(app, "an explicit selection further narrows a typed filter", ^bool {
        return app->rows.count == 1 && albums.numberOfRows == 2;
    });
    [albums selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
    waitFor(app, "the selected album limits the artist pane", ^bool {
        return artists.numberOfRows == 2;
    });
    typeInTable(artists, @"Artist 12");
    waitFor(app, "typing replaces the artist and subsequent album selections but keeps the album filter",
            ^bool {
                return artists.numberOfRows == 11 && !artists.numberOfSelectedRows &&
                       !albums.numberOfSelectedRows && app->categoryStates[2].nameFilter == "Album 12" &&
                       app->rows.count == 10;
            });
    NSRect all = [artists rectOfRow:0];
    click(artists, NSMakePoint(NSMidX(all), NSMidY(all)));
    waitFor(app, "All clears typed filters and selections", ^bool {
        return app->categoryStates[2].nameFilter.empty() && app->rows.count == 150 &&
               artists.numberOfRows >= 150;
    });
}

static void checkLibraryScrolling(Browser *app) {
    auto choose = [&](NSInteger index) {
        NSSegmentedControl *tabs = libraryTabs(app);
        tabs.selectedSegment = index;
        [app chooseLibrary:tabs];
    };
    auto waitForHome = [&] {
        waitFor(app, "Home has scrollable sources, categories and tracks", ^bool {
            return app->playlists.size() == scrollPlaylistCount && app->rows.count == 150 &&
                   app->categoryStates[0].count >= 20 && app->categoryStates[1].count >= 149 &&
                   app->categoryStates[2].count >= 15;
        });
        [app->window layoutIfNeeded];
    };
    auto atTop = [](NSTableView *table) {
        NSRect header = [table.headerView convertRect:table.headerView.bounds toView:table];
        return NSMaxY(header) == NSMinY([table rectOfRow:0]);
    };
    waitForHome();
    for (NSTableView *table in [app->panes arrayByAddingObject:app->tracks]) {
        check(atTop(table), "the first row of a new library is visible below the header");
    }
    NSTableColumn *title = [app->tracks tableColumnWithIdentifier:@"Title"];
    CGFloat width = title.width;
    title.width = NSWidth(app->tracks.enclosingScrollView.bounds) + 100;
    [app->tracks.enclosingScrollView tile];
    NSArray<NSTableView *> *tables =
        @[ app->sidebar, app->panes[0], app->panes[1], app->panes[2], app->tracks ];
    [app->sidebar scrollPoint:NSMakePoint(0, 79)];
    [app->panes[0] scrollPoint:NSMakePoint(0, 42)];
    [app->panes[1] scrollPoint:NSMakePoint(0, 1705)];
    [app->panes[2] scrollPoint:NSMakePoint(0, 73)];
    [app->tracks scrollPoint:NSMakePoint(87, 1667)];
    std::vector<NSPoint> saved;
    for (NSTableView *table in tables) {
        saved.push_back(table.visibleRect.origin);
        check(saved.back().y > 0, "each library table has been scrolled");
    }
    check(saved.back().x > 0, "tracks also scroll horizontally");

    choose(1);
    waitFor(app, "Office replaces the longer Home lists", ^bool {
        return app->rows.list && !app->rows.count && !app->sources.empty() &&
               app->categoryStates[1].pages.count(0);
    });
    [app->window layoutIfNeeded];
    check(NSMinX(app->tracks.visibleRect) == 0, "Office does not inherit Home's horizontal scroll");
    [app->tracks scrollPoint:NSMakePoint(27, 0)];
    choose(0);
    waitFor(app, "Local loads its track list", ^bool {
        return app->rows.list && !app->rows.pending;
    });
    check(NSMinX(app->tracks.visibleRect) == 0, "Local has a separate track position");
    [app->tracks scrollPoint:NSMakePoint(51, 0)];
    choose(1);
    waitFor(app, "Office reloads its tracks", ^bool {
        return app->rows.list && !app->rows.pending;
    });
    check(NSMinX(app->tracks.visibleRect) == 27, "Office remembers its own horizontal position");

    /* leave before any of Home's asynchronous requests can complete. */
    choose(2);
    choose(1);
    choose(2);
    waitForHome();
    [app->window displayIfNeeded];
    NSTableView *artists = app->panes[1];
    NSInteger artist = [artists rowsInRect:artists.visibleRect].location;
    NSInteger track = [app->tracks rowsInRect:app->tracks.visibleRect].location;
    waitFor(app, "restored pages have artist and track metadata", ^bool {
        return [app->rows trackAtRow:track].has_value() &&
               [[app tableView:artists objectValueForTableColumn:artists.tableColumns.firstObject
                                         row:artist] length];
    });
    for (NSUInteger i = 0; i < tables.count; ++i) {
        check(NSEqualPoints(tables[i].visibleRect.origin, saved[i]),
              "switching back restores each library table's scroll position");
    }

    NSTableView *genres = app->panes[0], *albums = app->panes[2];
    [genres scrollRowToVisible:0];
    [genres selectRowIndexes:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 16)]
        byExtendingSelection:NO];
    waitFor(app, "filtered genres leave scrollable results", ^bool {
        return app->rows.count > 100 && app->rows.count < 150 && app->categoryStates[1].count > 100 &&
               app->categoryStates[2].count >= 15;
    });
    auto scrollResults = [&] {
        [artists scrollPoint:NSMakePoint(0, 210)];
        [albums scrollPoint:NSMakePoint(0, 73)];
        [app->tracks scrollPoint:saved.back()];
        check(NSMinY(artists.visibleRect) > 0 && NSMinY(albums.visibleRect) > 0 &&
                  NSMinY(app->tracks.visibleRect) > 0,
              "all related lists are scrolled");
    };
    auto checkTop = [&](const char *why) {
        check(atTop(genres) && atTop(artists) && atTop(albums) && atTop(app->tracks), why);
        check(NSEqualPoints(app->sidebar.visibleRect.origin, saved.front()) &&
                  NSMinX(app->tracks.visibleRect) == saved.back().x,
              "All Genres preserves sources and horizontal scrolling");
    };
    scrollResults();
    [genres selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
    waitForHome();
    checkTop("All Genres scrolls other categories and tracks to the top");
    check(!genres.numberOfSelectedRows, "All Genres resets without remaining selected");

    scrollResults();
    NSRect allGenres = [genres rectOfRow:0];
    click(genres, NSMakePoint(NSMidX(allGenres), NSMidY(allGenres)));
    checkTop("clicking All Genres again returns the related lists to the top");

    app->search.stringValue = @"Song 123";
    typeInTable(artists, @"Artist 123");
    waitFor(app, "search and category filters narrow Home to one song", ^bool {
        return app->rows.count == 1 && app->categoryStates[1].count == 1 && app->categoryStates[2].count == 1;
    });
    [artists selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
    waitFor(app, "the selected artist has one album", ^bool {
        return app->categoryStates[2].count == 1 && [artists isRowSelected:1];
    });
    [albums selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
    waitFor(app, "Genres stays unselected with artist and album filters", ^bool {
        return !app->rows.pending && app->categoryStates[0].count == 1 && !genres.numberOfSelectedRows &&
               [artists isRowSelected:1] && [albums isRowSelected:1];
    });
    [app->tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
    click(genres, NSMakePoint(NSMidX(allGenres), NSMidY(allGenres)));
    check(!app->search.stringValue.length, "clicking All clears the track search");
    waitForHome();
    for (NSTableView *table in app->panes) {
        check(!table.numberOfSelectedRows, "All leaves every category deselected after loading");
        check(rowHasColor(table, 0, @"surface", 0), "All has no selection highlight");
    }
    check(!app->tracks.numberOfSelectedRows, "All clears the previous track selection");
    checkTop("All returns all three categories and the full track list to the top");
    title.width = width;

    [app toggleSource:0];
    auto parent = app->sidebar.selectedRow;
    check([sidebarTitle(app, parent + 1) isEqual:@"Playlist 2"] &&
              [sidebarTitle(app, parent + 2) isEqual:@"Playlist 10"],
          "remote source playlists expand immediately in natural order");
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow] byExtendingSelection:NO];
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:parent + 1] byExtendingSelection:NO];
    auto idBefore = app->playlist;
    auto oldCreate = [app creationMenu:[app->sidebar addButtonForSource:0]].itemArray.firstObject;
    choose(1);
    waitFor(app, "Office has independent source expansion", ^bool {
        return !app->sources.empty() && [app libraryView].expanded.empty();
    });
    [app newPlaylist:oldCreate];
    check(!app->playlistEditor, "an old source menu cannot target the same source ID in another library");
    choose(2);
    waitFor(app, "Home remembers the nested copy after switching tabs", ^bool {
        return app->playlist == idBefore && !app->rows.pending &&
               app->sourcePaneRows.at(app->sidebar.selectedRow).indented &&
               playlistInSection(app, @"Playlist 2", false);
    });
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow] byExtendingSelection:NO];
    waitForHome();
}

static void checkCategoryHeaderWidth(NSTableView *table) {
    NSScrollView *scroll = table.enclosingScrollView;
    NSScrollerStyle originalStyle = scroll.scrollerStyle;
    BOOL autohides = scroll.autohidesScrollers;

    /* capture the whole strip. drawing just the header misses the area
    above a scrollbar that takes up space beside the table. */
    scroll.autohidesScrollers = NO;
    for (NSScrollerStyle style : { NSScrollerStyleLegacy, NSScrollerStyleOverlay }) {
        scroll.scrollerStyle = style;
        [scroll tile];
        [scroll.window layoutIfNeeded];
        NSRect strip = [table.headerView convertRect:table.headerView.bounds toView:scroll];
        strip.origin.x = NSMinX(scroll.bounds);
        strip.size.width = NSWidth(scroll.bounds);
        NSBitmapImageRep *image = [scroll bitmapImageRepForCachingDisplayInRect:strip];
        [scroll cacheDisplayInRect:strip toBitmapImageRep:image];

        NSInteger middle = image.pixelsHigh / 2;
        NSColor *background = [image colorAtX:1 y:middle];
        check(matchesColor(background, [image colorAtX:image.pixelsWide - 2 y:middle]),
              "the category header background reaches both edges with either scrollbar style");
        bool titleVisible = false;
        for (NSInteger x = 0; x < image.pixelsWide; ++x) {
            if (!matchesColor(background, [image colorAtX:x y:middle])) {
                titleVisible = true;
                break;
            }
        }
        check(titleVisible, "the scrollbar corner does not paint over the category title");
        if (scroll.scrollerStyle == NSScrollerStyleOverlay) {
            NSPoint edge = NSMakePoint(NSMaxX(strip) - 1, NSMidY(strip));
            check([scroll hitTest:[scroll convertPoint:edge toView:scroll.superview]] == table.headerView,
                  "the full header remains draggable with overlay scrollbars");
        }
    }
    scroll.scrollerStyle = originalStyle;
    scroll.autohidesScrollers = autohides;
    [scroll tile];
}

static void checkTheme(Browser *app) {
    [app->window layoutIfNeeded];
    [app->window displayIfNeeded];
    checkCategoryHeaderWidth(app->panes[1]);
    NSTableHeaderView *header = app->tracks.headerView;
    NSRect frame = [header headerRectOfColumn:1];
    NSTableHeaderView *categories = app->panes[1].headerView;
    NSBitmapImageRep *categoryHeading = render(categories, categories.bounds, ^{
        [categories drawRect:categories.bounds];
    });
    NSBitmapImageRep *heading = render(header, header.bounds, ^{
        [header drawRect:header.bounds];
    });
    [header.effectiveAppearance performAsCurrentDrawingAppearance:^{
        NSColor *category = [categoryHeading colorAtX:2 y:categoryHeading.pixelsHigh / 2];
        NSColor *track = [heading colorAtX:NSMidX(frame) y:heading.pixelsHigh / 2];
        NSInteger divider = NSMinX(frame) - 1;
        check(matchesColor([heading colorAtX:divider y:3], track) &&
                  matchesColor([heading colorAtX:divider y:heading.pixelsHigh - 4], track),
              "the column separator ends inside the header without dark gaps");
        check(!matchesColor([heading colorAtX:divider y:heading.pixelsHigh / 2], track),
              "the column separator stays visible between headings");
        if (AppKitThemeIndex() == 2) {
            auto brightness = [](NSColor *color) {
                return [color colorUsingColorSpace:NSColorSpace.sRGBColorSpace].brightnessComponent;
            };
            for (NSString *key in @[ @"background", @"surface", @"surfaceAlt" ]) {
                CGFloat minimum = brightness(ThemeColor(key)) + 0.06;
                check(brightness(track) >= minimum, "dark track headings stand out from the window and rows");
                check(brightness(category) >= minimum,
                      "dark category headings stand out from the window and rows");
            }
        } else {
            check(matchesColor(category, ThemeColor(@"heading")),
                  "category headings use the theme heading color");
            check(matchesColor(track, ThemeColor(@"surfaceAlt")), "track headings use the alternate surface");
        }
    }];
    for (NSSlider *slider in @[ app->seek, app->volume ]) {
        double value = slider.doubleValue;
        BOOL enabled = slider.enabled;
        slider.enabled = YES;
        slider.doubleValue = 0.5;
        NSBitmapImageRep *bitmap = render(slider, slider.bounds, ^{
            [slider drawRect:slider.bounds];
        });
        [slider.effectiveAppearance performAsCurrentDrawingAppearance:^{
            check(matchesColor([bitmap colorAtX:bitmap.pixelsWide / 4 y:bitmap.pixelsHigh / 2],
                               ThemeColor(@"accent")),
                  "transport slider uses the theme accent for progress");
            check(matchesColor([bitmap colorAtX:3 * bitmap.pixelsWide / 4 y:bitmap.pixelsHigh / 2],
                               ThemeColor(@"background")),
                  "transport slider uses the theme background for the unfilled bar");
        }];
        NSSliderCell *cell = slider.cell;
        NSInteger center = NSMidX([cell knobRectFlipped:slider.flipped]);
        [slider.effectiveAppearance performAsCurrentDrawingAppearance:^{
            NSString *thumb = AppKitThemeIndex() == 1 ? @"surface" : @"mutedForeground";
            check(matchesColor([bitmap colorAtX:center y:bitmap.pixelsHigh / 2], ThemeColor(thumb)) &&
                      matchesColor([bitmap colorAtX:center + 3 y:bitmap.pixelsHigh / 2 + 5], ThemeColor(thumb)),
                  "rectangular slider thumbs stay light in all themes");
        }];
        for (double fraction : {0.1, 0.9}) {
            slider.doubleValue = slider.minValue + fraction * (slider.maxValue - slider.minValue);
            NSBitmapImageRep *bar = render(slider, slider.bounds, ^{
                [cell drawBarInside:cell.trackRect flipped:slider.flipped];
            });
            NSInteger center = NSMidX([cell knobRectFlipped:slider.flipped]);
            [slider.effectiveAppearance performAsCurrentDrawingAppearance:^{
                check(
                    matchesColor([bar colorAtX:center - 2 y:bar.pixelsHigh / 2], ThemeColor(@"accent")) &&
                        matchesColor([bar colorAtX:center + 2 y:bar.pixelsHigh / 2], ThemeColor(@"background")),
                    "the progress boundary stays underneath the slider thumb");
            }];
        }
        slider.doubleValue = value;
        slider.enabled = enabled;
    }
    for (NSTextField *label in
         @[ app->song, app->credits, app->clockLabel, app->durationLabel, app->volumePercent, app->status ]) {
        check(matchesColor(label.textColor, ThemeColor(@"foreground")), "readouts use the theme foreground");
    }
}

static void checkGlassThumbs(Browser *app, NSString *expected) {
    for (NSSlider *slider in @[ app->seek, app->volume ]) {
        double value = slider.doubleValue;
        slider.doubleValue = (slider.minValue + slider.maxValue) / 2;
        NSBitmapImageRep *bitmap = render(slider, slider.bounds, ^{
            [slider drawRect:slider.bounds];
        });
        NSSliderCell *cell = slider.cell;
        NSInteger center = NSMidX([cell knobRectFlipped:slider.flipped]);
        [slider.effectiveAppearance performAsCurrentDrawingAppearance:^{
            check(matchesColor([bitmap colorAtX:center y:bitmap.pixelsHigh / 2], ThemeColor(expected)),
                  "glass seek and volume handles stay light in both appearances");
        }];
        slider.doubleValue = value;
    }
}

static void checkGlassTint(Browser *app, BOOL light) {
    NSVisualEffectMaterial material = light ? NSVisualEffectMaterialPopover : NSVisualEffectMaterialSidebar;
    for (NSVisualEffectView *backdrop in
         @[ app->tabBackdrop, app->sidebarBackdrop, app->playbackBackdrop, app->summaryBackdrop ]) {
        check(backdrop.material == material,
              "light panes use the more translucent popover material and dark panes keep sidebar glass");
        NSView *tint = findView(backdrop, @"glassPanelTint");
        check(tint && NSEqualRects(tint.frame, backdrop.bounds), "the tint covers the entire glass pane");
        NSRect sample = NSMakeRect(0, 0, 4, 4);
        NSBitmapImageRep *bitmap = render(tint, sample, ^{
            [NSColor.clearColor setFill];
            NSRectFill(sample);
            [tint drawRect:sample];
        });
        NSColor *pixel = [bitmap colorAtX:2 y:2];
        if (!light) {
            check(pixel.alphaComponent == 0, "dark glass keeps its native backdrop");
            continue;
        }
        NSRect outside = NSMakeRect(0, NSMaxY(tint.bounds), 4, 4);
        NSBitmapImageRep *spill = render(tint, outside, ^{
            [NSColor.clearColor setFill];
            NSRectFill(outside);
            [tint drawRect:NSUnionRect(tint.bounds, outside)];
        });
        check([spill colorAtX:2 y:2].alphaComponent == 0, "light glass cannot tint neighboring panes");
        check(pixel.alphaComponent > 0 && pixel.alphaComponent <= 0.5,
              "the pane tint leaves at least half of the blurred material visible");
        NSBitmapImageRep *neutral = render(tint, sample, ^{
            [[NSColor colorWithSRGBRed:0.75 green:0.75 blue:0.75 alpha:1] setFill];
            NSRectFill(sample);
            [tint drawRect:sample];
        });
        [tint.effectiveAppearance performAsCurrentDrawingAppearance:^{
            NSString *key = backdrop == app->tabBackdrop ? @"tabStrip" : @"background";
            check(matchesColor([neutral colorAtX:2 y:2], ThemeColor(key)),
                  "light glass over a neutral material matches the solid pane color");
        }];
    }
}

static void checkGlassPanes(Browser *app) {
    NSView *spectrum = app->spectrumView;
    NSBitmapImageRep *stripBackground = render(spectrum, spectrum.bounds, ^{
        [NSColor.clearColor setFill];
        NSRectFill(spectrum.bounds);
        [spectrum drawRect:spectrum.bounds];
    });
    check([stripBackground colorAtX:0 y:0].alphaComponent == 0,
          "the spectrum leaves the glass behind the status readout visible");
    for (NSView *pane in @[ app->libraryBar.superview, app->sideView, app->transport, app->summaryPanel ]) {
        NSVisualEffectView *backdrop = (NSVisualEffectView *)pane.subviews.firstObject;
        check([backdrop isKindOfClass:NSVisualEffectView.class] &&
                  backdrop.blendingMode == NSVisualEffectBlendingModeBehindWindow &&
                  backdrop.state == NSVisualEffectStateActive && NSEqualRects(backdrop.frame, pane.bounds) &&
                  !backdrop.hidden,
              "the tab bar, Sources, playback bar and status strip use edge-to-edge behind-window blur");
    }
    NSView *bar = app->libraryBar;
    NSBitmapImageRep *strip = render(bar, bar.bounds, ^{
        [bar drawRect:bar.bounds];
    });
    check([strip colorAtX:strip.pixelsWide / 2 y:strip.pixelsHigh / 2].alphaComponent == 0,
          "the tab strip leaves the material visible");
    check(![app->playbackBackdrop.subviews.firstObject isKindOfClass:NSClassFromString(@"NSGlassEffectView")],
          "the playback bar has no second glass layer over the blur");
    check(NSHeight(app->transport.bounds) == 64 && NSWidth(app->seek.bounds) > 0 &&
              NSEqualSizes(app->transportContent.bounds.size, app->transport.bounds.size),
          "the playback bar keeps its full width and original height");
    NSScrollView *side = app->sidebar.enclosingScrollView;
    check(!side.drawsBackground && app->sidebar.backgroundColor.alphaComponent == 0 &&
              NSEqualSizes(side.bounds.size, app->sideView.bounds.size) &&
              NSContainsRect(app->sidebar.bounds, app->search.frame),
          "the sidebar fills the translucent area without covering the blur");
    for (NSTableView *table in [app->panes arrayByAddingObject:app->tracks]) {
        check(table.backgroundColor.alphaComponent == 1 && table.enclosingScrollView.drawsBackground,
              "the library tables remain opaque");
    }
}

static void checkPeakMeter(NSView *view, bool dark) {
    NSRect bounds = NSMakeRect(0, 0, 480, 26);
    NSBitmapImageRep *bitmap = render(view, bounds, ^{
        appkit::SpectrumLevels levels{};
        levels.fill(1);
        appkit::ControlStyle::current().drawSpectrum(bounds, levels, true, 144);
    });
    auto rgb = [](int r, int g, int b) {
        return [NSColor colorWithSRGBRed:r / 255. green:g / 255. blue:b / 255. alpha:1];
    };
    check(matchesColor([bitmap colorAtX:2 y:23], dark ? rgb(57, 210, 114) : rgb(50, 157, 110)) &&
              matchesColor([bitmap colorAtX:2 y:14], dark ? rgb(255, 207, 54) : rgb(209, 159, 36)) &&
              matchesColor([bitmap colorAtX:2 y:8], dark ? rgb(255, 145, 40) : rgb(221, 120, 47)) &&
              matchesColor([bitmap colorAtX:2 y:2], dark ? rgb(255, 86, 76) : rgb(209, 76, 66)),
          "the eight peak meter rows use the WTL palette from green to red");
    for (NSInteger row = 0; row < 8; ++row) {
        NSInteger y = 2 + row * 3;
        NSColor *color = [bitmap colorAtX:2 y:y];
        check(matchesColor([bitmap colorAtX:2 y:y + 1], color) &&
                  !matchesColor([bitmap colorAtX:2 y:y - 1], color) &&
                  !matchesColor([bitmap colorAtX:2 y:y + 2], color),
              "each peak meter row is two pixels high with a gap on both sides");
    }
    auto red = [&](NSInteger x) {
        return [[bitmap colorAtX:x y:2] colorUsingColorSpace:NSColorSpace.sRGBColorSpace].redComponent;
    };
    check(red(2) > red(122) && red(122) > red(242) && std::abs(red(242) - red(182)) < .01,
          "only the edges of the caption backing fade");
}

static void checkMenuBarPlayer(Browser *app) {
    if (AppKitSupportsGlass()) {
        [app toggleLiquidGlass:nil];
    }

    NSStatusItem *item = app->menuBarItem;
    NSTimer *clock = app->spectrumTimer;
    [item.button performClick:nil];
    auto panel = app->miniPlayer;
    check(panel.visible && app->window.visible && app->spectrumTimer == clock,
          "the mini-player opens alongside the library on one spectrum clock");
    [panel cancelOperation:nil];
    check(!app->miniPlayer && app->spectrumTimer == clock && app->spectrumCapturing,
          "dismissing the mini-player leaves the library spectrum running");

    [app->window performClose:nil];
    waitFor(app, "the library finishes hiding", ^{
        return !app->window.visible;
    });
    check(item.button && app->menuBarItem == item && !app->spectrumTimer &&
              ![app applicationShouldTerminateAfterLastWindowClosed:NSApp],
          "close hides the library and stops capture while playback continues");

    NSMenu *commands = [app menuBarCommands];
    check([commands itemWithTitle:@"Show musikcube"].action == @selector(restorePlayer:) &&
              [commands itemWithTitle:@"Quit"].action == @selector(terminate:) &&
              [commands itemWithTitle:@"Quit"].target == NSApp,
          "menu bar commands restore the window or quit the app");

    [app->menuBarItem.button performClick:nil];
    MenuBarPlayer *first = app->miniPlayer;
    [first cancelOperation:nil];
    check(!app->miniPlayer && !app->spectrumTimer, "Escape stops capture immediately");

    /* reopen before the old panel has finished fading. its dismissal
    must leave the new player and its controls alone. */
    [app->menuBarItem.button performClick:nil];
    auto mini = app->miniPlayer;
    waitFor(app, "the previous mini-player finishes hiding", ^{
        return !first.visible;
    });
    check(mini && mini != first && mini == app->miniPlayer, "reopening keeps the new panel");

    check(mini.visible && app->spectrumTimer && app->spectrumCapturing, "mini-player resumes capture");
    auto miniTitle = (NSTextField *)findControl(mini.contentView, @"miniTitle");
    check([miniTitle.stringValue isEqual:@"Song 123"], "mini-player follows the current track");

    /* a single tone exercises the actual FFT, the same clock as the main
    window, and the transition from idle to visible peaks and back. */
    auto meterPixels = ^NSData * {
        NSView *view = mini.meter;
        NSBitmapImageRep *bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
        [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
        return [NSData dataWithBytes:bitmap.bitmapData length:bitmap.bytesPerRow * bitmap.pixelsHigh];
    };

    NSData *quiet = meterPixels();
    waitFor(app, "mini-player responds to the playing tone", ^{
        return ![meterPixels() isEqual:quiet];
    });

    auto pause = (NSButton *)findControl(mini.contentView, @"miniPlay");
    [pause performClick:nil];
    waitFor(app, "mini-player pauses the shared playback service", ^{
        return !app->spectrumCapturing && [pause.toolTip isEqual:@"Play"];
    });
    check(app->spectrumTimer && ![meterPixels() isEqual:quiet], "mini-player keeps the decay tail");
    waitFor(app, "mini-player decays to idle", ^{
        return !app->spectrumTimer && [meterPixels() isEqual:quiet];
    });

    /* step the animation explicitly with the meter at rest. any changes
    to its pixels now come from the palette, not the playing tone. */
    auto solidCover = [](NSColor *color) {
        return [NSImage imageWithSize:NSMakeSize(90, 90) flipped:NO drawingHandler:^BOOL(NSRect rect) {
            [color setFill];
            NSRectFill(rect);
            return YES;
        }];
    };
    NSImage *red = solidCover(NSColor.redColor);
    NSImage *blue = solidCover(NSColor.blueColor);
    auto changeCover = [&](NSImage *image, BOOL animate) {
        return [mini transitionToCover:[image CGImageForProposedRect:nullptr context:nil hints:nil]
                              animated:animate];
    };
    NSView *cover = findView(mini.contentView, @"miniCover");
    auto centerPixel = [&] {
        NSBitmapImageRep *bitmap = [cover bitmapImageRepForCachingDisplayInRect:cover.bounds];
        [cover cacheDisplayInRect:cover.bounds toBitmapImageRep:bitmap];
        return [[bitmap colorAtX:bitmap.pixelsWide / 2 y:bitmap.pixelsHigh / 2]
            colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    };

    CGFloat titleWidth = miniTitle.frame.size.width;
    NSInteger savedTheme = AppKitThemeIndex();
    auto slider = (NSSlider *)findControl(mini.contentView, @"miniSeek");
    NSView *surface = mini.meter.superview;
    for (NSInteger theme : { 1, 2, 3 }) {
        ApplyAppKitTheme(theme);
        changeCover(nil, NO);
        auto background = render(surface, surface.bounds, ^{
            [surface drawRect:surface.bounds];
        });
        [NSApp.effectiveAppearance performAsCurrentDrawingAppearance:^{
            check(matchesColor([background colorAtX:180 y:200], ThemeColor(@"surface")) &&
                      matchesColor(miniTitle.textColor, ThemeColor(@"foreground")) &&
                      matchesColor(slider.trackFillColor, ThemeColor(@"accent")) &&
                      matchesColor([NSColor colorWithCGColor:pause.layer.backgroundColor],
                                   ThemeColor(@"foreground")) &&
                      matchesColor(pause.contentTintColor, ThemeColor(@"surface")),
                  "the coverless player uses the library text, accent and surface");
        }];

        [mini.meter fillMeter:1];
        auto bars = render(mini.meter, mini.meter.bounds, ^{
            [mini.meter drawRect:mini.meter.bounds];
        });
        CGFloat left = [bars colorAtX:42 y:3].alphaComponent;
        CGFloat behindTitle = [bars colorAtX:42 y:30].alphaComponent;
        check(left > .4 && behindTitle > .14 && behindTitle < .28,
              "the left peaks stay visible and soften behind the title");
        [mini.meter fillMeter:0];
    }
    ApplyAppKitTheme(savedTheme);
    changeCover(nil, NO);
    changeCover(red, NO);
    NSData *redMeter = meterPixels();
    check(!cover.hidden && ![redMeter isEqual:quiet] && miniTitle.frame.size.width < titleWidth &&
              matchesColor(miniTitle.textColor, NSColor.whiteColor),
          "a cover tints the meter and makes room beside the title");

    NSAnimation *fade = changeCover(blue, YES);
    check(fade.duration == 0.75 && [meterPixels() isEqual:redMeter], "the fade starts at the previous palette");
    fade.currentProgress = .5;
    NSColor *middle = centerPixel();
    NSData *mixedMeter = meterPixels();
    check(middle.redComponent > .3 && middle.blueComponent > .3 && middle.alphaComponent > .99 &&
              ![mixedMeter isEqual:redMeter] && ![mixedMeter isEqual:quiet],
          "the cover and meter blend together without exposing the background");

    NSAnimation *reverse = changeCover(red, YES);
    check(matchesColor(centerPixel(), middle) && [meterPixels() isEqual:mixedMeter],
          "a rapid skip starts at the current blend");
    reverse.currentProgress = 1;
    check([meterPixels() isEqual:redMeter] && centerPixel().redComponent > .8,
          "the last requested cover and palette win");

    NSAnimation *remove = changeCover(nil, YES);
    remove.currentProgress = .5;
    check(!cover.hidden && centerPixel().alphaComponent < 1 && NSMaxX(cover.frame) <= NSMinX(miniTitle.frame),
          "the text stays clear of the fading artwork");
    remove.currentProgress = 1;
    check(cover.hidden && [meterPixels() isEqual:quiet] && miniTitle.frame.size.width == titleWidth,
          "missing artwork restores the default spectrum and full title width");

    /* the fixture has no artwork. retain the previous colors until the
    asynchronous thumbnail lookup actually confirms that. */
    [app displayArtwork:red];
    waitFor(app, "the mini-player receives the current album artwork", ^{
        return [meterPixels() isEqual:redMeter];
    });
    [app updateArt];
    check(!app->art.contents && [meterPixels() isEqual:redMeter],
          "clearing the main artwork slot leaves the mini-player palette in place");
    waitFor(app, "missing artwork fades back to the default palette", ^{
        return cover.hidden && [meterPixels() isEqual:quiet];
    });

    /* the glass fades the rows, but each visible cell stays the same height. */
    NSView *meter = mini.meter;
    NSBitmapImageRep *grid = render(meter, meter.bounds, ^{
        [meter drawRect:meter.bounds];
    });
    check(NSMinY(meter.frame) > NSMaxY(pause.frame) && NSMinY(meter.frame) < NSMidY(slider.frame),
          "the mini-player spectrum ends at the timeline and clears the transport buttons");
    constexpr NSInteger peakColumn = 246, rowHeight = 7, gap = 2, upperRows = 8;
    for (NSInteger y = 0; y < upperRows * (rowHeight + gap); ++y) {
        bool cell = y % (rowHeight + gap) < rowHeight;
        check(([grid colorAtX:peakColumn y:y].alphaComponent > 0) == cell,
              "mini-player rows have equal height and spacing");
    }

    /* the Windows tray fade leaves about 41 percent of the peak opacity
    halfway down the grid. allow for rounding of faint, unlit cells. */
    CGFloat peakAlpha = [grid colorAtX:peakColumn y:0].alphaComponent;
    CGFloat middleAlpha = [grid colorAtX:peakColumn y:grid.pixelsHigh / 2].alphaComponent;
    check(middleAlpha > peakAlpha * .35 && middleAlpha < peakAlpha * .5 &&
              [grid colorAtX:peakColumn y:grid.pixelsHigh - 1].alphaComponent == 0,
          "the mini-player spectrum fades to transparent toward the seek bar");

    auto current = app->playback->State();
    check(current.has_value(), "a paused track supplies the timeline state");
    auto longTrack = *current;
    longTrack.duration = 10000 * 60;
    [mini displayTime:longTrack];
    NSControl *duration = findControl(mini.contentView, @"miniDuration");
    NSControl *elapsed = findControl(mini.contentView, @"miniElapsed");
    check([duration.stringValue isEqual:Time(longTrack.duration)] &&
              NSWidth([duration alignmentRectForFrame:duration.frame]) >= duration.intrinsicContentSize.width &&
              NSWidth(elapsed.frame) == NSWidth(duration.frame) && NSWidth(slider.frame) > 0,
          "expanded time readouts fit the mini-player timeline");
    NSRect seekFrame = slider.frame;
    longTrack.position = longTrack.duration - 1;
    [mini displayTime:longTrack];
    check(NSEqualRects(slider.frame, seekFrame), "a wider elapsed time keeps the seek bar still");
    [mini displayTime:*current];

    NSControl *chevron = findControl(mini.contentView, @"openFullPlayer");
    NSRect fullFrame = mini.frame;
    NSRect pausedSeek = slider.frame;
    mc_playback_state stopped = MC_PLAYBACK_STATE_DEFAULT;
    changeCover(red, NO);
    [mini displayTrack:nullptr loading:NO state:&stopped];
    [mini displayTime:stopped];
    [mini layoutIfNeeded];
    check(NSHeight(mini.frame) < .75 * NSHeight(fullFrame) && NSMaxY(mini.frame) == NSMaxY(fullFrame) &&
              cover.hidden && meter.hidden && slider.hidden && duration.hidden && elapsed.hidden,
          "stopping collapses the mini-player under the menu bar and removes the timeline");
    check([miniTitle.stringValue isEqual:@"Nothing playing"] && NSMinY(miniTitle.frame) > NSMaxY(pause.frame) &&
              NSMaxX(miniTitle.frame) < NSMinX(chevron.frame) && NSContainsRect(miniTitle.superview.bounds, chevron.frame) &&
              NSWidth(miniTitle.frame) >= miniTitle.intrinsicContentSize.width && pause.enabled,
          "the idle status, open button and play control fit the compact panel");
    [mini displayTrack:nullptr loading:YES state:&stopped];
    check(NSEqualRects(mini.frame, fullFrame) && !slider.hidden && !meter.hidden,
          "buffering expands the player before the track arrives");
    [app updateTransport];
    check(NSEqualRects(mini.frame, fullFrame) && [miniTitle.stringValue isEqual:@"Song 123"] &&
              !duration.hidden && !elapsed.hidden && NSEqualRects(slider.frame, pausedSeek),
          "a paused track keeps the full mini-player");

    [pause performClick:nil];
    waitFor(app, "mini-player resumes playback", ^{
        return app->spectrumCapturing && [pause.toolTip isEqual:@"Pause"];
    });

    /* seek backwards so the playback clock cannot pass the test on its own. */
    waitFor(app, "both timelines advance during playback", ^{
        return slider.doubleValue >= 1 && app->seek.doubleValue >= 1;
    });

    slider.doubleValue = 0;
    check([slider sendAction:slider.action to:slider.target], "mini-player sends the seek command");
    waitFor(app, "seeking in the mini-player rewinds playback and the main timeline", ^{
        auto state = app->playback->State();
        return state && state->position == 0 && app->seek.doubleValue == 0;
    });

    check([chevron.toolTip isEqualToString:@"Show musikcube"], "the chevron matches the menu bar command");
    [chevron performClick:nil];
    check(app->window.visible && app->menuBarItem == item && !app->miniPlayer,
          "the chevron restores the library without removing the icon");

    waitFor(app, "the chevron dismisses the mini-player", ^{
        return !mini.visible;
    });

    [app->window performClose:nil];
    check(![app applicationShouldHandleReopen:NSApp hasVisibleWindows:NO] && app->window.visible &&
              app->menuBarItem == item, "Dock reopen preserves the menu bar icon");
    if (AppKitSupportsGlass()) {
        [app toggleLiquidGlass:nil];
    }
}

static void checkSettingsMenu(Browser *app) {
    NSMenu *menu = [app settingsMenu];
    [menu update];
    NSMutableArray *entries = [NSMutableArray array];
    for (NSMenuItem *entry in menu.itemArray) {
        [entries addObject:entry.isSeparatorItem ? NSNull.null : entry.title];
        check(entry.hasSubmenu == [entry.title isEqual:@"Layout"], "only Layout opens a submenu");
    }
    check([entries isEqual:@[
        @"Audio…", @"Appearance…", @"Layout", NSNull.null,
        @"Local Libraries…", @"Remote Libraries…", @"Rescan Library", @"Stop Scan", NSNull.null,
        @"Use Local Daemon", @"Local Server…", NSNull.null,
        @"Plugins…", @"Advanced…", @"Activity Log"
    ]], "the gear menu groups player, library, network and maintenance commands");

    check([menu itemWithTitle:@"Local Libraries…"].enabled &&
              [menu itemWithTitle:@"Local Libraries…"].action == @selector(librarySettings:) &&
              [[menu itemWithTitle:@"Local Libraries…"].keyEquivalent isEqual:@"o"],
          "Settings opens the local library editor");
    for (NSString *name in @[ @"Rescan Library", @"Stop Scan" ]) {
        NSMenuItem *entry = [menu itemWithTitle:name];
        check(entry && entry.enabled == ![app browsingRemote], "library commands follow the selected library");
    }
    check([menu itemWithTitle:@"Local Server…"].enabled && [menu itemWithTitle:@"Remote Libraries…"].enabled &&
              [[menu itemWithTitle:@"Remote Libraries…"].keyEquivalent isEqual:@"k"],
          "local server settings and Remote Libraries are available from any library");
    if ([app browsingRemote]) {
        return;
    }
    auto layoutItem = [&](NSString *name) {
        NSMenu *submenu = [[app settingsMenu] itemWithTitle:@"Layout"].submenu;
        [submenu update];
        NSMenuItem *item = [submenu itemWithTitle:name];
        check(item.enabled, name.UTF8String);
        return item;
    };
    auto chooseLayout = [&](NSString *name) {
        NSMenuItem *item = layoutItem(name);
        check([NSApp sendAction:item.action to:item.target from:item], "perform layout command");
        [app->window layoutIfNeeded];
    };
    auto chooseTheme = [&](NSString *name) {
        NSPopUpButton *themes = app->appearanceChoice;
        [themes selectItemWithTitle:name];
        check([themes.titleOfSelectedItem isEqual:name] && [themes sendAction:themes.action to:themes.target],
              "select a theme in Appearance Settings");
        [app->window layoutIfNeeded];
    };
    auto toggle = [&](NSButton *button) {
        [button performClick:nil];
        [app->window layoutIfNeeded];
    };

    NSView *fields = app->settingsPanel.contentView;
    check([findView(fields, @"colorTint") isKindOfClass:NSColorWell.class] &&
              [app->appearanceChoice.itemTitles isEqual:AppKitThemes()] &&
              app->visualizerChoice.window == app->settingsPanel,
          "the dialog includes every theme, the tint picker and the visualizer selector");
    NSButton *colors = (NSButton *)findControl(fields, @"peakMeterColors");
    check(colors && !colors.state && !PeakMeterColorsEnabled(), "the status spectrum defaults to monochrome");
    toggle(colors);
    check(colors.state && PeakMeterColorsEnabled(), "the dialog enables peak meter colors");
    toggle(colors);
    check(!PeakMeterColorsEnabled(), "the dialog restores the monochrome spectrum");

    auto grid = app->transportContent.arrangedSubviews.firstObject;
    auto display = app->transportContent.arrangedSubviews.lastObject;
    NSButton *choice = (NSButton *)findControl(fields, @"flipTransportControls");
    check(choice && !choice.state, "a fresh profile places playback controls on the left");
    toggle(choice);
    check(choice.state && app->transportContent.arrangedSubviews.lastObject == grid &&
              std::abs(NSMaxX(grid.frame) - NSWidth(app->transportContent.bounds) + 12) <= 1 &&
              std::abs(NSMinX(display.frame) - 12) <= 1 &&
              std::abs(NSMinX(grid.frame) - NSMaxX(display.frame) - 12) <= 1,
          "flipping moves the grid to the right without reserving space for hidden artwork");
    toggle(choice);
    check(!choice.state && app->transportContent.arrangedSubviews.firstObject == grid,
          "the appearance panel restores the original transport controls");
    chooseLayout(@"Dock Sources on Right");
    chooseLayout(@"Dock Playback at Top");
    dragRightOf(app, 0, 1);
    chooseLayout(@"Genre Pane");
    check(app->dockView.sourcesRight && app->root.arrangedSubviews[1] == app->transport &&
              app->panes[0].enclosingScrollView.hidden && layoutItem(@"Dock Sources on Right").state &&
              layoutItem(@"Dock Playback at Top").state && !layoutItem(@"Genre Pane").state,
          "layout checkmarks reflect the current dock positions and genre visibility");
    NSScrollView *artists = app->panes[1].enclosingScrollView;
    NSScrollView *albums = app->panes[2].enclosingScrollView;
    check(NSMinX(albums.frame) - NSMaxX(artists.frame) == app->dockView.dividerThickness,
          "hiding a reordered genre pane leaves one divider between artists and albums");
    dragDivider(app, artists);
    dragRightOf(app, 1, 2);
    chooseLayout(@"Genre Pane");
    check(NSMaxX(albums.frame) < NSMinX(app->panes[0].enclosingScrollView.frame) &&
              NSMaxX(app->panes[0].enclosingScrollView.frame) < NSMinX(artists.frame),
          "restoring Genres preserves its slot and the new order of the other categories");
    check(NSWidth(app->panes[0].enclosingScrollView.frame) > 90, "restored genre pane has usable width");
    [app floatPane:@"category1" at:NSMakePoint(100, 500)];
    [app floatPane:@"player" at:NSMakePoint(200, 500)];
    chooseLayout(@"Dock Playback at Top");
    check(app->panes[1].window == app->floating[@"category1"] && app->floating.count == 1,
          "docking playback leaves the detached artist pane alone");
    chooseLayout(@"Dock Tabs at Bottom");
    check(layoutItem(@"Dock Tabs at Bottom").state &&
              app->root.arrangedSubviews.lastObject == app->libraryBar.superview,
          "the layout menu moves the tab bar and reflects its position");
    chooseLayout(@"Reset Layout");
    check(!layoutItem(@"Dock Tabs at Bottom").state && !app->floating.count &&
              !app->dockView.sourcesRight && app->root.arrangedSubviews.lastObject == app->transport &&
              layoutItem(@"Genre Pane").state,
          "reset returns floating panes and restores the default dock positions");
    for (NSUInteger i = 0; i < app->panes.count; ++i) {
        check((!i || NSMaxX(app->panes[i - 1].enclosingScrollView.frame) <
                         NSMinX(app->panes[i].enclosingScrollView.frame)) &&
                  NSWidth(app->panes[i].enclosingScrollView.frame) > 90,
              "reset restores the category order and widths");
    }
    chooseTheme(@"Light");
    checkTheme(app);
    chooseTheme(@"Dark");
    checkTheme(app);
    NSColorSpace *rgb = NSColorSpace.sRGBColorSpace;
    NSColor *darkBackground = [ThemeColor(@"background") colorUsingColorSpace:rgb];
    NSColor *darkText = [ThemeColor(@"foreground") colorUsingColorSpace:rgb];
    for (NSString *key in @[
             @"surface", @"surfaceAlt", @"heading", @"listHeader", @"categoryHeading", @"foreground",
             @"tabSurface"
         ]) {
        NSColor *color = [ThemeColor(key) colorUsingColorSpace:rgb];
        check(color.redComponent == color.greenComponent && color.greenComponent == color.blueComponent,
              "dark surfaces, headers and ordinary text stay neutral");
    }
    NSColor *selection = [ThemeColor(@"selection") colorUsingColorSpace:rgb];
    NSColor *playing = [ThemeColor(@"playing") colorUsingColorSpace:rgb];
    NSColor *accent = [ThemeColor(@"accent") colorUsingColorSpace:rgb];
    check(selection.blueComponent > selection.greenComponent &&
              selection.greenComponent > selection.redComponent &&
              playing.blueComponent > selection.blueComponent &&
              playing.blueComponent > playing.greenComponent &&
              matchesColor(ThemeColor(@"selectionText"), NSColor.whiteColor) &&
              matchesColor(ThemeColor(@"playingText"), NSColor.whiteColor),
          "dark selections and playing rows use distinct blues with white text");
    check(accent.blueComponent > accent.redComponent &&
              rowHasColor(app->sidebar, app->sidebar.selectedRow, @"accent", 0),
          "dark Sources selection has a blue accent band");
    NSButton *glass = (NSButton *)findView(fields, @"liquidGlass");
    if (AppKitSupportsGlass()) {
        check(glass != nil, "Liquid Glass is configurable on supported systems");
        toggle(glass);
        checkGlassThumbs(app, @"foreground");
        checkTransportButton(app, YES);
        checkGlassTint(app, NO);
        checkGlassPanes(app);
        check(rowHasColor(app->sidebar, app->sidebar.selectedRow, @"accent",
                          appkit::ControlStyle::current().sidebarInset + 3),
              "the glass selection keeps the blue Sources accent");
        chooseTheme(@"Light");
        checkGlassTint(app, YES);
        chooseTheme(@"Dark");
        checkGlassTint(app, NO);
        toggle(glass);
    }
    chooseTheme(@"Gruvbox Dark Medium");
    NSColor *gruvboxBackground = [ThemeColor(@"background") colorUsingColorSpace:rgb];
    check(darkBackground.brightnessComponent < gruvboxBackground.brightnessComponent &&
              !matchesColor(darkText, ThemeColor(@"foreground")),
          "switching from Dark to Gruvbox lightens the background and changes the text color");
    check([NSApp.appearance.name isEqual:NSAppearanceNameDarkAqua] &&
              [app->appearanceChoice.titleOfSelectedItem isEqual:@"Gruvbox Dark Medium"] &&
              app->appearanceChoice.indexOfSelectedItem == 3,
          "the selected theme applies to the app");
    checkTheme(app);
    if (AppKitSupportsGlass()) {
        check(!glass.state && !AppKitLiquidGlass() &&
                  app->tabBackdrop.hidden && app->sidebarBackdrop.hidden && app->playbackBackdrop.hidden &&
                  app->summaryBackdrop.hidden,
              "the appearance panel reflects the solid setting");
        NSInteger selection = app->sidebar.selectedRow;
        toggle(glass);
        checkGlassPanes(app);
        chooseLayout(@"Dock Playback at Top");
        chooseLayout(@"Dock Tabs at Bottom");
        chooseLayout(@"Dock Sources on Right");
        chooseTheme(@"Light");
        checkGlassThumbs(app, @"surface");
        checkTransportButton(app, YES);
        checkGlassTint(app, YES);
        NSView *trackPane = app->summaryPanel.superview;
        NSBitmapImageRep *pane = [trackPane bitmapImageRepForCachingDisplayInRect:trackPane.bounds];
        [trackPane cacheDisplayInRect:trackPane.bounds toBitmapImageRep:pane];
        check([pane colorAtX:4 y:4].alphaComponent > 0,
              "redrawing the track list leaves the glass status strip visible");
        check(rowHasColor(app->sidebar, app->sidebar.selectedRow, @"surface",
                          appkit::ControlStyle::current().sidebarInset + 3),
              "the light glass selection uses the same surface as the solid Sources selection");
        checkGlassPanes(app);
        check(glass.state && AppKitLiquidGlass() &&
                  app->sidebar.selectedRow == selection,
              "moving both panes and changing themes preserves glass and the selected row");

        [app floatPane:@"player" at:NSMakePoint(100, 500)];
        [app floatPane:@"sources" at:NSMakePoint(200, 500)];
        [app->floating[@"player"] layoutIfNeeded];
        [app->floating[@"sources"] layoutIfNeeded];
        checkGlassPanes(app);
        toggle(choice);
        [app->floating[@"player"] layoutIfNeeded];
        check(app->transportContent.arrangedSubviews.lastObject == grid &&
                  std::abs(NSMaxX(grid.frame) - NSWidth(app->transportContent.bounds) + 12) <= 1,
              "the floating player can flip its controls");
        [glass performClick:nil];
        check(!AppKitLiquidGlass() &&
                  app->playButton.window == app->floating[@"player"] &&
                  app->search.window == app->floating[@"sources"] && app->sidebarBackdrop.hidden &&
                  app->tabBackdrop.hidden && app->playbackBackdrop.hidden && app->summaryBackdrop.hidden &&
                  app->sidebar.enclosingScrollView.drawsBackground,
              "the panel can turn off glass while both panes are detached");
        [app->floating[@"player"] close];
        [app->floating[@"sources"] close];
        chooseLayout(@"Reset Layout");
        check(app->playButton.window == app->window && NSHeight(app->transport.frame) == 64 &&
                  app->search.window == app->window && [app->appearanceChoice.titleOfSelectedItem isEqual:@"Light"],
              "redocking restores the original panes without changing the theme");
        check(choice.state && app->transportContent.arrangedSubviews.lastObject == grid,
              "docking and theme changes preserve the transport preference");
        toggle(choice);
    }
    chooseTheme(@"Follow System");
    check(!NSApp.appearance && app->appearanceChoice.indexOfSelectedItem == 0, "restore the system theme");
}

static void checkTabPaging(Browser *app) {
    std::vector<LibraryTab> overflow;
    for (NSString *title in @[
             @"Local", @"One", @"Two", @"Three", @"Four", @"Five", @"Six", @"Seven", @"Eight",
             @"Long label that should be truncated"
         ]) {
        overflow.push_back({title, title});
    }
    [app->libraryBar displayTabs:overflow selected:9];
    [app->window layoutIfNeeded];
    NSButton *back = toolbarButton(app, @"previousTabPage");
    NSButton *next = toolbarButton(app, @"nextTabPage");
    NSButton *add = toolbarButton(app, @"addTab");
    auto visible = [&] { return libraryTabs(app).visibleRect; };
    NSRect lastPage = visible();
    check(NSMaxX(lastPage) == NSWidth(libraryTabs(app).bounds) && NSMinX(lastPage) > 0 &&
              fmod(NSWidth(lastPage) - 8, 130) == 0 && !back.hidden && !next.hidden && back.enabled &&
              !next.enabled && NSMaxX(add.frame) == NSMinX(back.frame) &&
              NSMaxX(back.frame) == NSMinX(next.frame),
          "overflow reveals the last tab and groups the pager after the add button");
    [app->libraryBar setScanCount:@7 forLibrary:@"Local"];
    NSRect group = add.frame;
    [back performClick:nil];
    waitFor(app, "paging moves one whole tab", ^bool {
        return NSMinX(libraryTabs(app).visibleRect) == NSMinX(lastPage) - 130;
    });
    overflow[9].title = @"Renamed";
    [app->libraryBar displayTabs:overflow selected:9];
    check(NSMinX(visible()) == NSMinX(lastPage) - 130 && libraryTabs(app).selectedSegment == 9 &&
              NSEqualRects(group, add.frame) && next.enabled,
          "paging and a background refresh preserve selection and the visible page");
    [next performClick:nil];
    waitFor(app, "paging forward stops at the last tab", ^bool {
        return NSEqualRects(libraryTabs(app).visibleRect, lastPage) && !next.enabled;
    });
    [app->libraryBar displayTabs:overflow selected:0];
    check(NSMinX(visible()) == 0 && !back.enabled && next.enabled, "selection reveals the first page");
    check([tabHint(libraryTabs(app), 0) isEqual:@"Indexing Local\nTracks processed: 7"],
        "the offscreen count follows Local back into view");
    [app->libraryBar setScanCount:nil forLibrary:@"Local"];
    NSRect original = app->window.frame;
    NSRect narrow = original;
    narrow.size.width = app->window.minSize.width;
    [app->libraryBar displayTabs:overflow selected:9];
    [app->window setFrame:narrow display:YES];
    [app->window layoutIfNeeded];
    check(NSWidth(visible()) < NSWidth(lastPage) && NSMaxX(visible()) == NSMaxX(lastPage) && !next.enabled,
          "resizing keeps the selected last tab fully visible");
    [app->window setFrame:original display:YES];
    [app->window layoutIfNeeded];
    check(NSEqualRects(visible(), lastPage), "growing the window fills empty tab slots");
    [app->libraryBar displayTabs:overflow selected:0];
    [next performClick:nil];
    waitFor(app, "scroll one tab away from Local", ^bool {
        return NSMinX(libraryTabs(app).visibleRect) == 130;
    });
    overflow.erase(overflow.begin() + 2);
    [app->libraryBar displayTabs:overflow selected:0];
    check(NSMinX(visible()) == 130, "closing a background tab keeps the page being browsed");
    [app syncTabs];
    check(back.hidden && next.hidden && NSMinX(visible()) == 0, "the pager retires when all tabs fit");
}

static void closeTab(Browser *app, NSInteger index) {
    NSSegmentedControl *tabs = libraryTabs(app);
    NSButton *button = nil;
    for (NSView *view in tabs.superview.subviews) {
        if ([view isKindOfClass:NSButton.class] &&
            [view.toolTip isEqual:[@"Close " stringByAppendingString:[tabs labelForSegment:index]]]) {
            button = (NSButton *)view;
        }
    }
    check(button != nil, "remote tab has a close button");
    click(button, NSMakePoint(NSMidX(button.bounds), NSMidY(button.bounds)));
    check(app->window.attachedSheet != nil, "clicking the close button asks for confirmation");
}

static bool centeredLibraryLabel(NSTableView *table, NSInteger column, NSInteger row) {
    NSTableCellView *cell = [table viewAtColumn:column row:row makeIfNecessary:YES];
    if (![cell isKindOfClass:NSTableCellView.class] || !cell.textField) {
        return false;
    }
    auto *text = cell.textField;
    const auto bounds = [text convertRect:text.bounds toView:table];
    return std::abs(NSMidY(bounds) - NSMidY([table rectOfRow:row])) <= 1;
}

static void checkScanIndicator(Browser *app) {
    check(std::abs(appkit::ScanPeriod(66) - 1.364) < 0.001 &&
        std::abs(appkit::ScanPeriod(108) - 1.532) < 0.001 &&
        appkit::ScanPeriod(10) == 1.35 && appkit::ScanPeriod(500) == 1.85, "rail width sets the bounded period");
    auto wrap = appkit::ScanSegment(0.86, false);
    auto middle = appkit::ScanSegment(0.36, false);
    auto still = appkit::ScanSegment(0.86, true);
    check(wrap.tail > 0.9 && std::abs(1 - wrap.tail - wrap.head) < 0.001 &&
        middle.head - middle.tail > 0.34 && still.tail == 0.31 && still.head == 0.69,
        "the moving stroke stretches, wraps and centers under Reduce Motion");
    check(std::abs(appkit::ScanOffset({ 0.35, 0.65 }, 0.5)) < 0.001 &&
        std::abs(appkit::ScanOffset({ 0.9, 0.1 }, 0.) - 0.42) < 0.001,
        "offsets split the largest gap including the wrap");

    NSSegmentedControl *tabs = libraryTabs(app);
    check(tabs.segmentCount == 1, "single Local tab");
    auto capture = [&] {
        auto *image = [tabs bitmapImageRepForCachingDisplayInRect:tabs.bounds];
        [tabs cacheDisplayInRect:tabs.bounds toBitmapImageRep:image];
        return image;
    };
    for (NSString *name in @[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]) {
        app->window.appearance = [NSAppearance appearanceNamed:name];
        for (BOOL bottom : { YES, NO }) {
            [app dockTabsAtBottom:bottom];
            [app->window layoutIfNeeded];
            scanTestReduceMotion = false;
            auto *before = capture();
            NSString *summary = app->status.stringValue;
            mc_indexer_event event = MC_INDEXER_EVENT_DEFAULT;
            [app indexerEvent:event forLibrary:0];
            check([tabHint(tabs, 0) isEqual:@"Indexing Local\nTracks processed: 0"] &&
                [summary isEqual:app->status.stringValue], "scan start belongs to Local and preserves the summary");
            auto *during = capture();
            auto changed = [&](NSInteger x, NSInteger y) {
                x = x * before.pixelsWide / NSWidth(tabs.bounds);
                y = y * before.pixelsHigh / NSHeight(tabs.bounds);
                return ![[before colorAtX:x y:y] isEqual:[during colorAtX:x y:y]];
            };
            check(changed(17, 24) && changed(78, 23) && !changed(14, 24) && !changed(81, 24) &&
                !changed(45, 22) && !changed(45, 25), "the lone tab rail stays below its label in both docks");
            scanTestReduceMotion = true;
            [NSWorkspace.sharedWorkspace.notificationCenter
                postNotificationName:NSWorkspaceAccessibilityDisplayOptionsDidChangeNotification object:nil];
            auto *still = capture();
            auto pixel = [&](NSInteger x) {
                return [still colorAtX:x * still.pixelsWide / NSWidth(tabs.bounds)
                    y:24 * still.pixelsHigh / NSHeight(tabs.bounds)];
            };
            check([pixel(37) isEqual:pixel(58)] && ![pixel(37) isEqual:pixel(34)] && [pixel(34) isEqual:pixel(62)],
                "Reduce Motion centers a fixed segment while the scan is running");
            [app->libraryBar setScanCount:@17 forLibrary:appkit::defaultLocalTabID];
            check([tabHint(tabs, 0) hasSuffix:@"17"] &&
                [still.TIFFRepresentation isEqual:capture().TIFFRepresentation],
                "count changes leave the stationary segment in place");
            [app->libraryBar setScanCount:nil forLibrary:appkit::defaultLocalTabID];
            check([tabHint(tabs, 0) isEqual:@"Local"] &&
                [before.TIFFRepresentation isEqual:capture().TIFFRepresentation],
                "ending a scan restores the entire tab");
        }
    }
    scanTestReduceMotion.reset();
    app->window.appearance = nil;

    std::vector<LibraryTab> items {
        { appkit::defaultLocalTabID, @"Local" },
        { @"2", @"Archive" },
        { @"3", @"Office", @"No network", TabKind::RemoteStream },
    };
    LibraryBar *bar = app->libraryBar;
    [bar displayTabs:items selected:2];
    [bar setScanCount:@0 forLibrary:appkit::defaultLocalTabID];
    mc_indexer_event event = MC_INDEXER_EVENT_DEFAULT;
    event.type = MC_INDEXER_PROGRESS;
    event.payload.updates = 1248;
    [app indexerEvent:event forLibrary:2];
    check(app->scanRefresh == ScanRefresh::None, "background progress leaves the selected lists alone");
    NSString *count = [NSNumberFormatter localizedStringFromNumber:@1248 numberStyle:NSNumberFormatterDecimalStyle];
    NSString *archive = [@"Indexing Archive\nTracks processed: " stringByAppendingString:count];
    tabs = libraryTabs(app);
    check([tabHint(tabs, 1) isEqual:archive] && [tabHint(tabs, 2) containsString:@"No network"] &&
        [[tabs.superview viewWithTag:1].toolTip isEqual:@"Close Archive"],
        "background scans preserve close and remote hints");
    std::swap(items[1], items[2]);
    [bar displayTabs:items selected:1];
    tabs = libraryTabs(app);
    check([tabHint(tabs, 2) isEqual:archive] && [tabHint(tabs, 0) hasPrefix:@"Indexing Local"],
        "both scans survive reordering while a remote tab is selected");
    event.type = MC_INDEXER_CANCELLED;
    [app indexerEvent:event forLibrary:2];
    check([tabHint(tabs, 2) isEqual:@"Archive"] && [tabHint(tabs, 0) hasPrefix:@"Indexing Local"],
        "cancelling one scan leaves the other running");
    [bar setScanCount:@1 forLibrary:@"2"];
    [bar setScanCount:nil forLibrary:appkit::defaultLocalTabID];
    [app syncTabs];
    [bar displayTabs:items selected:1];
    check([[libraryTabs(app) toolTipForSegment:2] isEqual:@"Archive"], "closing drops the count before reopening");
    [app syncTabs];
}

static void checkScanBatches(TestBrowser *test) {
    Browser *app = test;
    auto ready = ^bool {
        return !app->rows.pending && !app->rows.refreshingForScan && app->scanRefresh == ScanRefresh::None &&
            std::all_of(app->categoryStates.begin(), app->categoryStates.end(),
                [](const auto &pane) { return pane.count && pane.pending.empty(); });
    };
    waitFor(app, "initial categories", ready);
    test.holdScanFinish = YES;
    auto batch = [&](int number) {
        test.scanFinished = NO;
        NSString *path = [NSString stringWithFormat:@"%@/batch%d", Text(getenv("XDG_CONFIG_HOME")), number];
        check(app->library->AddIndexerPath(*app->core, path.fileSystemRepresentation) == MC_OK, "scan one batch");
        waitFor(app, "committed batch", ^bool { return test.scanFinished; });
    };
    auto *tracks = app->tracks;
    [tracks scrollRowToVisible:100];
    CGFloat y = NSMinY(tracks.visibleRect);
    batch(0);
    waitFor(app, "progress alone grows All Tracks", ^bool {
        return app->rows.count == 151 && ready();
    });
    check(NSMinY(tracks.visibleRect) == y, "live results retain the scroll position");
    auto version = app->rows.generation;
    auto title = trackCell(app, @"Title", 100);
    mc_indexer_event progress = MC_INDEXER_EVENT_DEFAULT;
    progress.type = MC_INDEXER_PROGRESS;
    progress.payload.updates = 7;
    [app indexerEvent:progress forLibrary:0];
    [app applyDataRefresh];
    check(app->rows.refreshingForScan && title.length && [title isEqual:trackCell(app, @"Title", 100)] &&
        app->categoryStates[1].pages.count(0), "old tracks and artist labels stay available while reading");
    auto pending = app->categoryStates[1].pending;
    for (int i = 0; i < 3; ++i) {
        [app indexerEvent:progress forLibrary:0];
    }
    [app applyDataRefresh];
    check(pending == app->categoryStates[1].pending && app->rows.generation == version,
        "progress bursts leave the pending read alone");
    [tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:100] byExtendingSelection:NO];
    waitFor(app, "selection during a scan read", ready);
    check(tracks.selectedRow == 100 && app->rows.generation == version,
        "a new selection prevents both pending and queued track replacements");
    auto genres = app->categoryStates[0].count;
    auto artists = app->categoryStates[1].count;
    auto albums = app->categoryStates[2].count;
    batch(1);
    waitFor(app, "all categories grow around a selected track", ^bool {
        return app->categoryStates[0].count > genres && app->categoryStates[1].count > artists &&
            app->categoryStates[2].count > albums && ready();
    });
    check(tracks.selectedRow == 100 && app->rows.generation == version && app->rows.count == 151,
        "a selected track holds the current list");
    [tracks deselectAll:nil];
    batch(2);
    waitFor(app, "the next batch resumes tracks", ^bool { return app->rows.count == 153 && ready(); });
    auto *artistPane = app->panes[1];
    [artistPane selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
    waitFor(app, "artist filter", ^bool { return ready() && app->rows.count < 153; });
    version = app->rows.generation;
    [app indexerEvent:progress forLibrary:0];
    [app applyDataRefresh];
    check(ready() && app->rows.generation == version && artistPane.selectedRow == 1, "artist filters pause both reads");
    [app resetFiltersFromCategory:artistPane];
    waitFor(app, "back to All Tracks", ^bool { return ready() && app->rows.count == 153; });
    [app indexerEvent:progress forLibrary:0];
    [app applyDataRefresh];
    check(app->rows.refreshingForScan, "progress resumes after clearing the artist filter");
    test.holdScanFinish = NO;
    mc_indexer_event event = MC_INDEXER_EVENT_DEFAULT;
    event.type = MC_INDEXER_CANCELLED;
    [app indexerEvent:progress forLibrary:0];
    [app indexerEvent:event forLibrary:0];
    [app applyDataRefresh];
    check(!app->rows.refreshingForScan && [[libraryTabs(app) toolTipForSegment:0] isEqual:@"Local"] &&
            app->rows.pending,
        "cancellation restores the tooltip and requests the final refresh");
    waitFor(app, "final All Tracks read", ready);
    typeInTable(app->panes[0], @"New genre 3");
    typeInTable(app->panes[1], @"New artist 3");
    waitFor(app, "two empty typed filters", ^bool {
        return !app->rows.count && !app->categoryStates[0].filterRequest &&
            !app->categoryStates[1].filterRequest;
    });
    auto path = std::string(getenv("XDG_CONFIG_HOME")) + "/batch3";
    check(app->library->AddIndexerPath(*app->core, path) == MC_OK, "add the first matching track");
    waitFor(app, "both filters resolve after indexing", ^bool {
        return ready() && app->rows.count == 1 && [trackCell(app, @"Title", 0) isEqual:@"New track 3"];
    });
    check(app->categoryStates[0].nameFilter == "New genre 3" &&
            app->categoryStates[1].nameFilter == "New artist 3",
        "the typed filters remain visible");
    [app resetFiltersFromCategory:artistPane];
}

static void checkQueueRefresh(Browser *app) {
    auto *table = app->tracks;
    auto pending = app->categoryStates[1].pending;
    table.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Title" ascending:YES] ];
    check(!pending.empty() && pending == app->categoryStates[1].pending, "sorting leaves category reads alone");
    waitFor(app, "title order and pending artists", ^bool {
        return !app->rows.pending && app->rows.count == 154 && app->categoryStates[1].pending.empty() &&
            [trackCell(app, @"Title", 4) isEqual:@"Song 000"];
    });
    std::vector<size_t> positions;
    for (size_t i = 4; i < 134; ++i) {
        positions.push_back(i);
    }
    positions.push_back(4);
    auto list = app->rows.list->CopyRows(positions.data(), positions.size());
    check(app->playback->InsertResult(list, MC_PLAYBACK_TRACK_APPEND) == MC_OK,
        "queue duplicate on another page");
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow] byExtendingSelection:NO];
    waitFor(app, "queue and totals", ^bool {
        return app->rows.count == 131 && [app->status.stringValue hasPrefix:@"song count: 131"];
    });
    table.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Rating" ascending:YES] ];
    [table scrollRowToVisible:0];
    waitFor(app, "sorted first occurrence", ^bool {
        return !app->rows.sorting && [trackCell(app, @"Rating", 0) isEqual:@"•••••"];
    });
    [app->window makeFirstResponder:table];
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
    auto version = app->rows.generation;
    auto directory = std::string(getenv("XDG_CONFIG_HOME")) + "/other";
    api::Library::OpenLocal(*app->core, directory, api::LibraryAccess::ReadWrite);
    auto settings = appkit::SavedLibraries();
    settings.locals.push_back(settings.ExistingLocal("Archive", directory));
    auto archive = settings.locals.back().id;
    settings.SetOpen(archive, true);
    check(appkit::SaveLibraries(settings) == MC_OK, "save Archive");
    [app updateLocalTabs];
    auto summary = app->status.stringValue;
    [app clickRating:4 row:0];
    [app openLocal:archive];
    waitFor(app, "updated rating", ^bool {
        return !app->rows.sorting &&
            ([trackCell(app, @"Rating", 0) isEqual:@"★★★★•"] || [app->rows sourceRow:129] == 0);
    });
    check([app->rows sourceRow:129] == 0 && [app->rows sourceRow:130] == 130,
        "rating reorders both occurrences in the queue");
    check(app->rows.generation == version && table.selectedRow == 129 && app->window.firstResponder == table,
        "sorting the same queue keeps the selected occurrence and keyboard focus");
    check([summary isEqual:app->status.stringValue], "a rating leaves queue totals alone");
    [table scrollRowToVisible:130];
    waitFor(app, "both sorted occurrences have the new rating", ^bool {
        return [trackCell(app, @"Rating", 129) isEqual:@"★★★★•"] &&
            [trackCell(app, @"Rating", 130) isEqual:@"★★★★•"];
    });
    NSRect cell = [table frameOfCellAtColumn:[table columnWithIdentifier:@"Title"] row:127];
    click(table, NSMakePoint(NSMidX(cell), NSMidY(cell)), 1, NSEventModifierFlagShift);
    check([table.selectedRowIndexes isEqual:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(127, 3)]],
        "Shift-click extends from the remapped occurrence");

    [app clickRating:4 row:129];
    waitFor(app, "restore the original rating order", ^bool {
        return !app->rows.sorting && [app->rows sourceRow:0] == 0;
    });
    check(table.selectedRow == 128 && table.selectedRowIndexes.count == 3 && [table isRowSelected:0] &&
            [table isRowSelected:129],
        "the focused occurrence is independent of the selected range");
    [table scrollRowToVisible:0];
    cell = [table frameOfCellAtColumn:[table columnWithIdentifier:@"Title"] row:2];
    click(table, NSMakePoint(NSMidX(cell), NSMidY(cell)), 1, NSEventModifierFlagShift);
    check([table.selectedRowIndexes isEqual:[NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 3)]],
        "the original range anchor follows its occurrence independently of focus");

    table.sortDescriptors = @[];
    [table scrollRowToVisible:0];
    waitFor(app, "first original occurrence", ^bool {
        return [trackCell(app, @"Title", 0) isEqual:@"Song 000"];
    });
    [table scrollRowToVisible:130];
    waitFor(app, "second original occurrence", ^bool {
        return [trackCell(app, @"Title", 130) isEqual:@"Song 000"];
    });
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:130] byExtendingSelection:NO];
    NSString *root = Text(getenv("XDG_CONFIG_HOME"));
    NSData *file = [NSData dataWithContentsOfFile:[root stringByAppendingPathComponent:@"replacement.wav"]];
    check([file writeToFile:[root stringByAppendingPathComponent:@"Music/000.wav"] atomically:YES],
        "replace the duplicate's tags and duration");
    check(app->localTabs.at(0).origin.ScheduleScan(*app->core, MC_INDEXER_REBUILD) == MC_OK,
        "rebuild background library");
    waitFor(app, "new title and totals on an unchanged queue", ^bool {
        return [trackCell(app, @"Title", 130) isEqual:@"Retagged"] &&
            [app->status.stringValue containsString:@"running time: 0:24"];
    });
    check(table.selectedRow == 130 && app->rows.generation == version, "a scan preserves queue identity");
    [table scrollRowToVisible:0];
    waitFor(app, "the first page also refreshes", ^bool {
        return [trackCell(app, @"Title", 0) isEqual:@"Retagged"];
    });

    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow] byExtendingSelection:NO];
    auto path = std::string(getenv("XDG_CONFIG_HOME")) + "/batch0";
    check(app->library->AddIndexerPath(*app->core, path) == MC_OK, "index one Archive track");
    waitFor(app, "Archive track ready", ^bool {
        return !app->rows.pending && app->rows.count == 1 &&
            [trackCell(app, @"Title", 0) isEqual:@"New track 0"] &&
            [app->status.stringValue hasPrefix:@"song count: 1 "];
    });
    check(app->playback->InsertResult(*app->rows.list, MC_PLAYBACK_TRACK_APPEND) == MC_OK,
        "append Archive to the local queue");
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow] byExtendingSelection:NO];
    table.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Library" ascending:YES] ];
    waitFor(app, "Archive sorts before Local", ^bool {
        return !app->rows.sorting && app->rows.count == 132 && [app->rows sourceRow:0] == 131;
    });
    [table selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
    settings = appkit::SavedLibraries();
    settings.locals.back().name = "Studio";
    check(appkit::SaveLibraries(settings) == MC_OK, "rename Archive to Studio");
    [app updateLocalTabs];
    waitFor(app, "Studio sorts after Local", ^bool {
        return !app->rows.sorting && [app->rows sourceRow:131] == 131;
    });
    check(table.selectedRow == 0 && table.selectionAnchor == 0,
        "renaming a library keeps the selected duplicate and range anchor");
}

static void checkPlaylistRefresh(TestBrowser *test) {
    using Sidebar = appkit::DataRefresh::Sidebar;
    Browser *app = test;
    [app defaultLocalLibrary:nil];
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow] byExtendingSelection:NO];
    auto *table = app->tracks;
    table.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Rating" ascending:NO] ];
    [table scrollRowToVisible:1];
    waitFor(app, "library sorted by rating", ^bool {
        return app->sidebarRead == Sidebar::None && !app->rows.pending && app->rows.count == 154 &&
            [trackCell(app, @"Rating", 1) isEqual:@"•••••"];
    });
    auto trackId = app->rows.list->Id([app->rows sourceRow:1]);
    auto artists = app->categoryStates[1].generation;
    [app clickRating:5 row:1];
    waitFor(app, "rating edit moves the track to the top", ^bool {
        return !app->rows.pending && app->rows.list->Id([app->rows sourceRow:0]) == trackId &&
            [trackCell(app, @"Rating", 0) isEqual:@"★★★★★"];
    });
    check(app->categoryStates[1].generation == artists, "rating order leaves categories alone");

    auto saved = [](mc_result result, int64_t, std::string_view) {
        check(result == MC_OK, "save fixture playlist");
    };
    app->library->SavePlaylistByIds(*app->core, 0, "Open", {trackId}, saved);
    app->library->SavePlaylistByIds(*app->core, 0, "Other", {trackId}, saved);
    mc_playlist_create_options options = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
    options.name = "Five stars";
    app->library->CreateSmartPlaylist(*app->core, options, {api::Predicate::AtLeast("rating", 5)}, saved);
    waitFor(app, "saved playlists appear", ^bool {
        return app->sidebarRead == Sidebar::None && app->playlists.size() == 3;
    });
    auto row = [app](NSString *name) -> NSInteger {
        for (NSInteger i = 0; i < app->sidebar.numberOfRows; ++i) {
            if ([sidebarTitle(app, i) isEqual:name]) {
                return i;
            }
        }
        return -1;
    };
    auto open = [&](NSString *name) {
        check(row(name) >= 0, "playlist is visible");
        [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:row(name)] byExtendingSelection:NO];
        waitFor(app, "open playlist", ^bool {
            return app->playlist && !app->rows.pending && app->rows.count == 1 &&
                [trackCell(app, @"Rating", 0) isEqual:@"★★★★★"];
        });
    };
    open(@"Open");
    auto reads = test.trackReads;
    auto sources = test.sourceReads;
    [app renamePlaylist:nil];
    [app commitPlaylistName:@"Renamed"];
    waitFor(app, "rename open playlist", ^bool {
        return !app->editing && app->sidebarRead == Sidebar::None && row(@"Renamed") >= 0;
    });
    auto append = [&](NSString *name) {
        check(dropRows(app, table, [NSIndexSet indexSetWithIndex:0], app->sidebar, row(name)),
            "append to playlist");
        waitFor(app, "playlist acknowledgement", ^bool {
            return !app->editing && app->sidebarRead == Sidebar::None && !app->rows.pending;
        });
    };
    append(@"Other");
    check(test.trackReads == reads && test.sourceReads == sources,
        "rename and other append leave displayed rows alone");
    append(@"Renamed");
    check(app->rows.count == 2 && test.sourceReads == sources &&
            app->rows.list->PlaylistTrackId(0) != app->rows.list->PlaylistTrackId(1),
        "an append to the open playlist refreshes occurrences without sources");

    /* open the new result before its sidebar entry arrives. */
    test.holdPlaylistReads = YES;
    options.name = "Fresh five stars";
    app->library->CreateSmartPlaylist(*app->core, options, {api::Predicate::AtLeast("rating", 5)},
        [app](mc_result result, int64_t saved, std::string_view) {
            check(result == MC_OK, "create another rating-based playlist");
            [app openSavedPlaylist:saved owner:std::nullopt];
        });
    waitFor(app, "new smart playlist before sidebar delivery", ^bool {
        return ![app selectedPlaylist] && !app->rows.pending && app->rows.count == 1 &&
            [trackCell(app, @"Rating", 0) isEqual:@"★★★★★"];
    });
    [app clickRating:5 row:0];
    waitFor(app, "rating acknowledged before sidebar delivery", ^bool {
        return !app->rows.pending && (!app->rows.count || [trackCell(app, @"Rating", 0) isEqual:@"•••••"]);
    });
    check(!app->rows.count, "a rating updates membership before the sidebar knows the playlist kind");
    test.holdPlaylistReads = NO;
    [app refreshPlaylists];
    waitFor(app, "new playlist appears in sidebar", ^bool { return [app selectedPlaylist] != nullptr; });

    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:row(@"Renamed")] byExtendingSelection:NO];
    waitFor(app, "unrated manual playlist", ^bool {
        return !app->rows.pending && app->rows.count == 2 && [trackCell(app, @"Rating", 0) isEqual:@"•••••"];
    });
    reads = test.trackReads;
    [app clickRating:5 row:0];
    waitFor(app, "manual playlist rating", ^bool { return [trackCell(app, @"Rating", 0) isEqual:@"★★★★★"]; });
    check(test.trackReads == reads, "a known manual playlist needs only metadata");
    open(@"Five stars");
    [app clickRating:5 row:0];
    waitFor(app, "rating removes the only matching smart playlist track", ^bool {
        return !app->rows.pending && !app->rows.count;
    });

    [app refreshSidebar];
    [app refreshPlaylists];
    check(app->sidebarRead == Sidebar::All && test.sourceReads == sources + 1,
        "playlist refresh waits for pending sources");
    waitFor(app, "joined sidebar and follow-up playlists", ^bool {
        return app->sidebarRead == Sidebar::None;
    });
    check(!app->sources.empty() && test.sourceReads == sources + 1, "the first read still supplies sources");
}

static void checkLocalLibraries(Browser *app, const char *fixture) {
    auto editor = [&] { return app->window.attachedSheet; };
    auto field = [&](NSString *key) {
        auto *control = findControl(editor().contentView, key);
        check(control != nil, key.UTF8String);
        return control;
    };
    auto list = [&] { return (NSTableView *)field(@"localLibraries"); };
    auto press = [&](NSString *key) { [field(key) performClick:nil]; };
    auto finish = [&](NSString *key) {
        press(key);
        waitFor(app, "close local library editor", ^bool {
            return !app->window.attachedSheet;
        });
    };
    auto nameField = [&] {
        NSTableCellView *cell = [list() viewAtColumn:1 row:list().selectedRow makeIfNecessary:YES];
        return cell.textField;
    };
    auto rename = [&](NSString *title) {
        NSTextView *text = (NSTextView *)nameField().currentEditor;
        check(text && editor().firstResponder == text, "the selected library row has keyboard focus");
        [text insertText:title replacementRange:NSMakeRange(0, text.string.length)];
        check(nameField().currentEditor == text, "validation keeps the inline field editor active");
    };
    auto open = [&] {
        NSMenuItem *entry = [[app settingsMenu] itemWithTitle:@"Local Libraries…"];
        check([NSApp sendAction:entry.action to:entry.target from:entry], "open local library editor");
        [editor() layoutIfNeeded];
        check([editor().title isEqual:@"Local Libraries"] && centered(editor(), app->window),
            "local library sheet opens over the browser");
    };
    NSMenu *menu = [app addLibraryMenu];
    check(menu.numberOfItems == 2 && [[menu itemAtIndex:0].title isEqual:@"New local library…"] &&
        [[menu itemAtIndex:1].title isEqual:@"New remote library…"],
        "the add menu offers local then remote creation");
    auto create = [&] {
        NSMenuItem *entry = [[app addLibraryMenu] itemAtIndex:0];
        check([NSApp sendAction:entry.action to:entry.target from:entry], "add a local library from the strip");
        [editor() layoutIfNeeded];
        check(list().numberOfRows == appkit::SavedLibraries().locals.size() + 2 &&
            list().selectedRow == list().numberOfRows - 1 && !field(@"apply").enabled,
            "the add menu selects one unsaved local row");
    };
    create();
    sendKey(editor(), @"\r", 0, kVK_Return);
    check(editor() && nameField().currentEditor && editor().firstResponder == nameField().currentEditor &&
        !field(@"apply").enabled, "Return keeps an empty library name in edit mode");
    sendKey(editor(), @"\e", 0, kVK_Escape);
    check(editor() && editor().firstResponder == list() && list().numberOfRows == 1 &&
        list().selectedRow == 0 && field(@"apply").enabled,
        "Escape discards an unnamed new library and returns to Local");
    press(@"new");
    NSRect firstRow = [list() frameOfCellAtColumn:1 row:0];
    click(list(), NSMakePoint(NSMidX(firstRow), NSMidY(firstRow)));
    check(list().numberOfRows == 1 && list().selectedRow == 0 && field(@"apply").enabled,
        "clicking another row discards an untouched new library");
    press(@"new");
    rename(@"   ");
    [editor() makeFirstResponder:field(@"paths")];
    check(list().numberOfRows == 1 && field(@"apply").enabled,
        "leaving a whitespace-only new name discards its row");
    press(@"new");
    rename(@"Discard");
    finish(@"cancel");
    check(appkit::SavedLibraries().locals.empty() && !app->activeLocal, "cancel leaves Local alone");
    open();
    auto scan = [&] { return (NSButton *)field(@"scanOnStartup"); };
    auto cleanup = [&] { return (NSButton *)field(@"removeMissingFiles"); };
    check(!findControl(editor().contentView, @"name"), "there is no separate name field");
    check(scan().state && cleanup().state, "both scan options default to enabled");
    [scan() performClick:nil];
    [cleanup() performClick:nil];
    check(list().numberOfRows == 1 && !field(@"remove").enabled && !nameField().editable &&
        ![[list() viewAtColumn:0 row:0 makeIfNecessary:YES] isEnabled], "default local library is permanent");
    NSURL *url = [NSURL fileURLWithPath:Text(fixture) isDirectory:YES];
    check([NSApp sendAction:@selector(addPaths:) to:editor() from:@[ url ]] && field(@"removePath").enabled,
        "music folders on the default library can be edited");
    press(@"removePath");
    check(((NSTableView *)field(@"paths")).numberOfRows == 0 && !field(@"removePath").enabled,
        "the last music folder can be removed without removing the default library");
    press(@"new");
    check(!field(@"apply").enabled, "new libraries require a name");
    check(scan().state && cleanup().state, "new libraries have independent scan defaults");
    rename(@"LOCAL");
    check(!field(@"apply").enabled && showsEntireMessage((NSTextField *)field(@"message")),
        "duplicate names are rejected and the error is readable");
    rename(@"127.0.0.1");
    check(!field(@"apply").enabled, "local names cannot shadow a saved remote");
    finish(@"cancel");
    check(appkit::SavedLibraries().locals.empty(), "cancel does not save a new local library");

    open();
    check(scan().state && cleanup().state, "Cancel discards changes to both scan options");
    [scan() performClick:nil];
    finish(@"apply");
    create();
    rename(@"   ");
    sendKey(editor(), @"\r", 0, kVK_Return);
    check(editor() && nameField().currentEditor && !field(@"apply").enabled,
        "Return keeps a whitespace-only library name in edit mode");
    NSString *title = @"Recordings from the very long concert tour";
    rename(title);
    sendKey(editor(), @"\r", 0, kVK_Return);
    check(editor() && editor().firstResponder == list() && !nameField().currentEditor &&
        [nameField().stringValue isEqual:title], "Return finishes the inline name without applying the sheet");
    sendKey(editor(), @"\r", 0, kVK_Return);
    check(nameField().currentEditor, "Return starts a rename on the selected library");
    sendKey(editor(), @"\e", 0, kVK_Escape);
    check(editor() && editor().firstResponder == list() && !nameField().currentEditor,
        "Escape before typing leaves the library sheet open");
    sendKey(editor(), @"\r", 0, kVK_Return);
    rename(@"Temporary");
    sendKey(editor(), @"\e", 0, kVK_Escape);
    check(editor() && !nameField().currentEditor && [nameField().stringValue isEqual:title],
        "Escape restores the previous name and keeps the sheet open");
    sendKey(editor(), @"\r", 0, kVK_Return);
    rename(@"   ");
    [editor() makeFirstResponder:list()];
    check(list().numberOfRows == 2 && [nameField().stringValue isEqual:title] && field(@"apply").enabled,
        "leaving a cleared rename restores the previous name");
    press(@"new");
    rename(@"Unfinished");
    sendKey(editor(), @"\e", 0, kVK_Escape);
    check(list().numberOfRows == 2 && list().selectedRow == 1 && [nameField().stringValue isEqual:title] &&
        field(@"apply").enabled, "canceling the first name keeps the previously named draft");
    [cleanup() performClick:nil];
    auto *sheet = editor();
    auto *paths = (NSTableView *)field(@"paths");
    check([NSApp sendAction:@selector(addPaths:) to:sheet from:@[ url, url ]] && paths.numberOfRows == 1,
        "the directory picker deduplicates music folders");
    [sheet layoutIfNeeded];
    captureWindow(sheet, getenv("APPKIT_LOCAL_PNG"), false);
    check(centeredLibraryLabel(list(), 1, 0) && centeredLibraryLabel(list(), 1, 1) &&
        centeredLibraryLabel(paths, 0, 0),
        "library names and music folders are vertically centered in their rows");
    auto frame = [&](NSView *view) { return [view convertRect:view.bounds toView:sheet.contentView]; };
    const auto libraryPane = frame(list().enclosingScrollView);
    const auto pathPane = frame(paths.enclosingScrollView);
    check(NSMinY(libraryPane) == NSMinY(pathPane) && NSMaxY(libraryPane) == NSMaxY(pathPane) &&
        NSMinX(libraryPane) == NSWidth(sheet.contentView.bounds) - NSMaxX(pathPane) &&
        NSMidY(frame(field(@"new"))) == NSMidY(frame(field(@"addPath"))),
        "both lists and their actions line up with matching outer margins");
    check(std::abs(NSMaxX(frame(field(@"apply"))) - NSMaxX(pathPane)) <= 1,
        "Apply lines up with the music folders pane when there is no message");
    auto *expanded = (NSButton *)field(@"addPath");
    expanded.title = @"Add several music directories at once…";
    ((NSButton *)field(@"open")).title = @"Open an existing library…";
    scan().title = @"Scan this library every time the app starts";
    cleanup().title = @"Remove files that are no longer available from this music library";
    NSString *detail = [@"An expanded message must leave room for the action buttons. "
        stringByAppendingString:@"A second sentence should wrap onto another line without clipping."];
    check([NSApp sendAction:@selector(showMessage:) to:sheet from:detail], "show a long validation message");
    [sheet layoutIfNeeded];
    captureWindow(sheet, getenv("APPKIT_LOCAL_WIDE_PNG"), false);
    check(NSWidth(expanded.frame) >= expanded.intrinsicContentSize.width &&
        NSMaxX(expanded.frame) <= NSMinX(field(@"removePath").frame) &&
        NSMaxX(frame(field(@"message"))) <= NSMinX(frame(field(@"cancel"))) &&
        std::abs(NSMaxX(frame(field(@"apply"))) - NSMaxX(frame(paths.enclosingScrollView))) <= 1 &&
        showsEntireMessage((NSTextField *)field(@"message")), "expanded messages and folder actions fit together");
    check(NSWidth(scan().frame) >= scan().intrinsicContentSize.width &&
        NSWidth(cleanup().frame) >= cleanup().intrinsicContentSize.width &&
        NSMaxX(frame(scan())) < NSMinX(frame(cleanup())), "expanded scan options fit without overlapping");
    for (NSString *key in @[ @"addPath", @"removePath", @"new", @"open", @"remove", @"apply" ]) {
        NSControl *button = field(key);
        check(NSContainsRect(sheet.contentView.bounds, [button convertRect:button.bounds toView:nil]),
            "local library controls fit the sheet with a long name");
    }
    finish(@"apply");
    waitFor(app, "new tab alongside Local", ^bool {
        return libraryTabs(app).segmentCount == 2 && [[libraryTabs(app) labelForSegment:1] isEqual:title];
    });
    check(app->library->IndexerPaths(*app->core).empty() && libraryTabs(app).selectedSegment == 0,
        "editing another library leaves the active library and its music folders unchanged");
    auto editTab = [&](NSInteger index) {
        NSSegmentedControl *tabs = libraryTabs(app);
        NSInteger active = tabs.selectedSegment;
        NSMenu *context = [tabs menuForEvent:mouseEvent(tabs, NSEventTypeRightMouseDown, tabCenter(tabs, index))];
        NSMenuItem *edit = [context itemWithTitle:@"Edit Library…"];
        check(edit && [NSApp sendAction:edit.action to:edit.target from:edit], "edit a local tab by right-clicking");
        check(list().selectedRow == index && list().numberOfRows == 2,
            "the local library editor selects the clicked library without creating a draft");
        finish(@"cancel");
        check(libraryTabs(app).selectedSegment == active, "editing a background tab keeps the active library");
    };
    editTab(1);
    libraryTabs(app).selectedSegment = 1;
    [app chooseLibrary:libraryTabs(app)];
    waitFor(app, "named local library indexes its own music", ^bool {
        return app->activeLocal && [app canScanLibrary] && app->tracks.numberOfRows == 150;
    });
    editTab(0);
    check(app->library->IndexerPaths(*app->core).size() == 1 && [libraryTabs(app) imageForSegment:1] == ThemeIcon(@"computer"),
        "named local tab selects the indexed database and uses the local icon");
    appkit::SavePreferences();
    auto saved = musik::cube::LibrarySettings::Read();
    check(saved.selected == app->activeLocal && saved.locals.size() == 1 && saved.IsOpen(saved.locals[0].id) &&
        saved.remotes.size() == 1, "save mixed libraries and the selected local tab together");
    check(!saved.defaultLocal.scan_on_startup && saved.defaultLocal.remove_missing_files &&
        saved.locals[0].options.scan_on_startup && !saved.locals[0].options.remove_missing_files,
        "the named library's settings do not affect the default library");

    create();
    rename(@"Discard another");
    finish(@"cancel");
    check(app->activeLocal == saved.selected && appkit::SavedLibraries().locals.size() == 1,
        "cancel leaves the active named library selected");
    open();
    check(list().selectedRow == 1 && scan().state && !cleanup().state,
        "the sheet opens with the selected library's scan options");
    for (int i = 0; i < 2; ++i) {
        [(NSButton *)[list() viewAtColumn:0 row:1 makeIfNecessary:YES] performClick:nil];
    }
    finish(@"apply");
    check(musik::cube::LibrarySettings::Read().selected == saved.selected && app->activeLocal == saved.selected,
        "closing and reopening the active local tab in one edit keeps the selection");
    open();
    const auto cell = [list() frameOfCellAtColumn:1 row:1];
    const auto point = NSMakePoint(NSMidX(cell), NSMidY(cell));
    click(list(), point);
    click(list(), point, 2);
    check(nameField().currentEditor, "double-click begins inline naming");
    rename(@"Concert tapes");
    check(((NSTableView *)field(@"paths")).numberOfRows == 1, "inline editing preserves the selected folders");
    finish(@"apply");
    check([Text(appkit::SavedLibraries().locals.front().name) isEqual:@"Concert tapes"] &&
        appkit::SavedLibraries().locals.front().id == saved.locals.front().id,
        "Apply commits the active inline edit without replacing the library");
    open();
    auto *primary = (NSButton *)[list() viewAtColumn:0 row:0 makeIfNecessary:YES];
    check(primary.enabled, "another tab allows hiding the default library");
    [primary performClick:nil];
    finish(@"apply");
    waitFor(app, "hide only the default tab", ^bool {
        return app->activeLocal && libraryTabs(app).segmentCount == 1 &&
            !appkit::SavedLibraries().IsOpen(musik::cube::DefaultLocalLibrary);
    });
    [app defaultLocalLibrary:nil];
    check(libraryTabs(app).segmentCount == 2 && libraryTabs(app).selectedSegment == 1,
        "a temporary fallback appears after saved tabs");
    dragLibraryTab(app, 1, 0);
    check(musik::cube::LibrarySettings::Read().order == std::vector<musik::cube::LibraryId> { saved.selected },
        "dragging the temporary fallback preserves the saved tab order");
    /* the explicit menu command also reopens the hidden default tab for the next launch. */
    [app defaultLocalLibrary:NSApp.mainMenu];
    const auto restored = musik::cube::LibrarySettings::Read();
    check(!app->activeLocal && restored.IsOpen(musik::cube::DefaultLocalLibrary) &&
            restored.selected == musik::cube::DefaultLocalLibrary,
        "choosing the default library persists the reopened tab and selection");
    libraryTabs(app).selectedSegment = 0;
    [app chooseLibrary:libraryTabs(app)];
    waitFor(app, "return to the named tab after reopening the default", ^bool {
        return app->activeLocal == saved.locals.front().id && app->tracks.numberOfRows == 150;
    });
    open();
    auto *toggle = (NSButton *)[list() viewAtColumn:0 row:1 makeIfNecessary:YES];
    [toggle performClick:nil];
    finish(@"apply");
    waitFor(app, "hiding the active library returns to Local", ^bool {
        return !app->activeLocal && libraryTabs(app).segmentCount == 1 && app->tracks.numberOfRows == 0;
    });
    check(!appkit::SavedLibraries().IsOpen(saved.locals[0].id) && app->library->IndexerPaths(*app->core).empty(),
        "the hidden library remains editable and Local still has no music folders");
    NSString *directory = Text(saved.locals.front().directory);
    NSString *offline = [directory stringByAppendingString:@"-offline"];
    auto *files = NSFileManager.defaultManager;
    check([files moveItemAtPath:directory toPath:offline error:nullptr], "take the hidden library offline");
    NSString *summary = app->status.stringValue;
    auto completed = std::make_shared<bool>(false);
    app->localTabs.at(saved.locals.front().id).origin.ScheduleScan(*app->core, MC_INDEXER_SCAN_ALL,
        [completed](mc_result result, std::string_view) {
            check(result == MC_ERROR_IO, "the offline scan fails");
            *completed = true;
        });
    waitFor(app, "background scan completion", ^bool { return *completed; });
    check([files moveItemAtPath:offline toPath:directory error:nullptr], "restore the hidden library");
    check([app->activity.lastObject containsString:@"Concert tapes"], "report the failed background library");
    check(!app->activeLocal && app->tracks.numberOfRows == 0 && [app->status.stringValue isEqual:summary],
        "the background failure leaves Local selected with its own summary");
    auto forget = [&] {
        open();
        [list() selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
        check(((NSTableView *)field(@"paths")).numberOfRows == 1, "hidden library retains its folder");
        press(@"remove");
        check(editor().attachedSheet != nil, "forgetting a library asks for confirmation");
        [editor() endSheet:editor().attachedSheet returnCode:NSAlertFirstButtonReturn];
        waitFor(app, "remove just the named library", ^bool {
            return ((NSTableView *)findControl(app->window.attachedSheet.contentView, @"localLibraries")).numberOfRows == 1;
        });
        finish(@"apply");
    };
    forget();
    NSString *file = [Text(saved.locals.front().directory) stringByAppendingPathComponent:@"musik.db"];
    check(appkit::SavedLibraries().locals.empty() && [NSFileManager.defaultManager fileExistsAtPath:file],
        "forgetting the library preserves the database");

    open();
    auto choose = [&](NSURL *directory) {
        check([NSApp sendAction:@selector(addLibraryAtURL:) to:editor() from:directory], "choose library directory");
    };
    choose(url);
    check(list().numberOfRows == 1 && [field(@"message").stringValue containsString:@"musik.db"],
        "a missing database is rejected without creating a library");
    NSURL *existing = [NSURL fileURLWithPath:file.stringByDeletingLastPathComponent isDirectory:YES];
    choose(existing);
    check(!field(@"addPath").enabled && scan().enabled && cleanup().enabled,
        "pending libraries have editable scan options before their music folders can be loaded");
    rename(@"Reopened");
    choose([existing URLByAppendingPathComponent:@"."]);
    check(list().numberOfRows == 2 && [field(@"message").stringValue containsString:@"already"],
        "an alias of a pending library cannot be added twice");
    [(NSButton *)[list() viewAtColumn:0 row:1 makeIfNecessary:YES] performClick:nil];
    press(@"apply");
    check(editor().attachedSheet && appkit::SavedLibraries().locals.empty(), "even a hidden library needs confirmation");
    [editor() endSheet:editor().attachedSheet returnCode:NSAlertSecondButtonReturn];
    waitFor(app, "decline the upgrade", ^bool { return !editor().attachedSheet; });
    check(editor() && appkit::SavedLibraries().locals.empty(), "declining keeps the edit unsaved");
    press(@"apply");
    [editor() endSheet:editor().attachedSheet returnCode:NSAlertFirstButtonReturn];
    waitFor(app, "reopen in place", ^bool { return !editor(); });
    const auto &reopened = appkit::SavedLibraries().locals;
    check(reopened.size() == 1 && reopened.front().name == "Reopened" &&
        reopened.front().directory == saved.locals.front().directory &&
        !appkit::SavedLibraries().IsOpen(reopened.front().id), "reuse the original database under its new name");
    forget();
}

static void checkConnections(TestBrowser *test, bool interactive) {
    Browser *app = test;
    auto field = [&](NSString *key) {
        NSControl *control = findControl(app->window.attachedSheet.contentView, key);
        check(control != nil, key.UTF8String);
        return control;
    };
    auto list = [&] { return (NSTableView *)field(@"connections"); };
    auto openEditor = [&] {
        NSMenuItem *entry = [[app settingsMenu] itemWithTitle:@"Remote Libraries…"];
        check([NSApp sendAction:entry.action to:entry.target from:entry], "open remote connections");
        NSWindow *sheet = app->window.attachedSheet;
        [sheet layoutIfNeeded];
        check([sheet.title isEqual:@"Remote Libraries"] && centered(sheet, app->window),
              "open the Remote Libraries editor");
        check(interactive || sheet.alphaValue == 0, "background sheet stays invisible");
        auto bounds = [&](NSView *view) { return [view convertRect:view.bounds toView:nil]; };
        CGFloat gap = NSMinY(bounds(field(@"playback"))) - NSMaxY(bounds(field(@"apply")));
        check(gap >= 4 && gap <= 20, "the action row sits just below the playback option");
    };
    auto press = [&](NSString *key) { [field(key) performClick:nil]; };
    auto popup = [&](NSString *key) { return (NSPopUpButton *)field(key); };
    auto choose = [&](NSString *key, NSString *title) {
        auto *button = popup(key);
        check(button.enabled && [button itemWithTitle:title], "streaming option is available");
        [button selectItemWithTitle:title];
        [button sendAction:button.action to:button.target];
    };
    auto finish = [&](NSString *key) {
        NSWindow *sheet = app->window.attachedSheet;
        press(key);
        waitFor(app, "close connection editor", ^bool {
            return app->window.attachedSheet != sheet;
        });
    };
    auto respond = [&](NSWindow *parent, NSModalResponse response) {
        check(parent.attachedSheet != nil, "confirmation sheet is present");
        [parent endSheet:parent.attachedSheet returnCode:response];
        waitFor(app, "close confirmation sheet", ^bool {
            return !parent.attachedSheet;
        });
    };
    auto select = [&](NSInteger row) {
        [list() selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
    };
    auto toggle = [&](NSInteger row) {
        NSButton *box = [list() viewAtColumn:0 row:row makeIfNecessary:YES];
        check([box isKindOfClass:NSButton.class], "connection has an independent checkbox");
        NSInteger before = box.state;
        click(box, NSMakePoint(NSMidX(box.bounds), NSMidY(box.bounds)));
        check(box.state != before, "one click toggles the checkbox");
    };
    auto type = [&](NSString *key, NSString *value) {
        NSTextField *input = (NSTextField *)field(key);
        check([input.window makeFirstResponder:input], "focus connection field");
        NSTextView *editor = (NSTextView *)input.currentEditor;
        check(editor != nil, "connection field accepts edits");
        [editor insertText:value replacementRange:NSMakeRange(0, editor.string.length)];
        [input.window makeFirstResponder:nil];
    };
    check(libraryTabs(app).selectedSegment == 0 && libraryTabs(app).segmentCount == 1 &&
              !app->window.attachedSheet,
          "a saved server does not override Local on startup");
    NSArray *saved = appkit::RemoteConnections();
    check(saved.count == 1 && [saved[0][@"password"] isEqual:@"test-only"],
          "load the closed connection and password from the shared library settings");
    auto create = [&] {
        NSMenuItem *entry = [[app addLibraryMenu] itemAtIndex:1];
        check([NSApp sendAction:entry.action to:entry.target from:entry], "add a remote library from the strip");
        [app->window.attachedSheet layoutIfNeeded];
        auto *name = (NSTextField *)field(@"name");
        check(list().numberOfRows == appkit::RemoteConnections().count + 1 &&
            list().selectedRow == list().numberOfRows - 1 && name.currentEditor &&
            name.window.firstResponder == name.currentEditor && [field(@"host").stringValue isEqual:@"localhost"],
            "the add menu focuses exactly one new connection with the usual defaults");
        [(NSTextView *)name.currentEditor insertText:@"Draft" replacementRange:NSMakeRange(0, 0)];
        check([name.stringValue isEqual:@"Draft"], "typing immediately edits the connection name");
    };
    create();
    finish(@"cancel");
    check([saved isEqual:appkit::RemoteConnections()] && !app->activeRemote, "cancel discards the new connection");
    openEditor();
    check(list().numberOfRows == 1 && [field(@"password").stringValue isEqual:@"test-only"],
          "the saved server can be edited without connecting");
    check(centeredLibraryLabel(list(), 1, 0), "remote library titles line up with the tab checkboxes");
    check(NSWidth(field(@"ws").frame) >= 64 && NSWidth(field(@"http").frame) == NSWidth(field(@"ws").frame),
          "both port fields have usable widths");
    check(popup(@"transcode").selectedTag == MC_REMOTE_TRANSCODE_ORIGINAL && !field(@"format").enabled,
          "existing connections stream original files by default");
    choose(@"transcode", @"Transcode unrecognized formats");
    choose(@"bitrate", @"96 kbps");
    choose(@"format", @"Opus");
    check([field(@"password").stringValue isEqual:@"test-only"], "encoding changes preserve credentials");
    type(@"ws", @"7907");
    check(!field(@"password").stringValue.length, "changing endpoint clears the previous password");
    type(@"password", @"discard");
    toggle(0);
    finish(@"cancel");
    check(!app->remoteTabs.count && [saved isEqual:appkit::RemoteConnections()],
          "cancel discards connection and credential changes");
    openEditor();
    toggle(0);
    NSString *root = NSProcessInfo.processInfo.environment[@"XDG_CONFIG_HOME"];
    NSString *path = [root stringByAppendingPathComponent:@"musikcube/libraries.json.lock"];
    FILE *lock = fopen(path.fileSystemRepresentation, "a");
    check(lock && !flock(fileno(lock), LOCK_EX | LOCK_NB), "hold the shared settings writer lock");
    press(@"apply");
    fclose(lock);
    check(app->window.attachedSheet && [field(@"message").stringValue containsString:@"Try again"] &&
              !app->remoteTabs.count && ![appkit::OpenRemoteIDs() count],
          "a failed save keeps the draft open and leaves live tabs alone");
    finish(@"apply");
    waitFor(app, "failed attempt completes", ^bool {
        return !app->pendingRemote;
    });
    check(!app->window.attachedSheet && !appkit::SavedLibraries().selected && libraryTabs(app).segmentCount == 2 &&
              libraryTabs(app).selectedSegment == 0,
          "a failed connection keeps its tab and leaves Local usable");
    auto offline = [&](NSInteger index) {
        NSImage *icon = [libraryTabs(app) imageForSegment:index];
        NSString *hint = [libraryTabs(app) toolTipForSegment:index];
        return icon && icon != ThemeIcon(@"network-server") && icon != ThemeIcon(@"network-live") &&
               [hint containsString:@"Offline"] && [hint containsString:@"reconnect"];
    };
    check(offline(1) && [[libraryTabs(app) labelForSegment:1] isEqual:@"127.0.0.1"],
          "an offline tab keeps its name and shows a distinct icon and retry hint");
    RemoteTab *failed = app->remoteTabs.firstObject;
    check(!app->dockView.hidden, "a background failure leaves the selected library visible");
    click(libraryTabs(app), NSMakePoint(NSMaxX(libraryTabs(app).bounds) - 70, 13));
    check(app->pendingRemote == failed && !offline(1) && libraryTabs(app).selectedSegment == 1,
          "click selects the offline tab immediately while retrying");
    waitFor(app, "retry completes", ^bool {
        return !app->pendingRemote;
    });
    check(offline(1) && app->remoteTabs.count == 1 && app->remoteTabs.firstObject == failed &&
              !app->window.attachedSheet,
          "a repeated failure keeps one editable tab");
    check(libraryTabs(app).selectedSegment == 1 && app->activeRemote == failed && [app browsingRemote] &&
              !app->rows.list && !app->library,
          "the disconnected tab stays selected without exposing the previous library");
    [app->window layoutIfNeeded];
    auto message = (NSTextField *)findControl(app->root, @"connectionMessage");
    NSString *detail = [[libraryTabs(app) toolTipForSegment:1] componentsSeparatedByString:@"\n"].lastObject;
    check(message && !message.hiddenOrHasHiddenAncestor && [message.stringValue containsString:detail] &&
              app->sidebar.hiddenOrHasHiddenAncestor && app->tracks.hiddenOrHasHiddenAncestor &&
              app->panes[1].enclosingScrollView.hiddenOrHasHiddenAncestor,
          "the selected server's connection error replaces the library panes");
    NSRect messageFrame = [message convertRect:message.bounds toView:nil];
    NSRect bar = [app->libraryBar convertRect:app->libraryBar.bounds toView:nil];
    NSRect player = [app->transport convertRect:app->transport.bounds toView:nil];
    check(std::abs(NSMidX(messageFrame) - NSMidX(bar)) < 1 &&
              std::abs(NSMidY(messageFrame) - (NSMinY(bar) + NSMaxY(player)) / 2) < 1,
          "the connection error is centered between the tab bar and transport");
    NSAttributedString *formatted = [message.attributedStringValue copy];
    click(message, NSMakePoint(NSMidX(message.bounds), NSHeight(message.bounds) * 0.75));
    [app->window displayIfNeeded];
    check(!message.selectable && !message.currentEditor, "the connection error cannot be selected");
    check([message.attributedStringValue isEqualToAttributedString:formatted],
          "clicking the connection error preserves its formatting");
    /* a centered field can still draw its attributed text flush left. */
    NSBitmapImageRep *bitmap = [message bitmapImageRepForCachingDisplayInRect:message.bounds];
    [message cacheDisplayInRect:message.bounds toBitmapImageRep:bitmap];
    NSInteger left = bitmap.pixelsWide, right = 0;
    for (NSInteger y = 0; y < bitmap.pixelsHigh; y += 2) {
        for (NSInteger x = 0; x < bitmap.pixelsWide; x += 2) {
            if ([bitmap colorAtX:x y:y].alphaComponent > 0.3) {
                left = std::min(left, x);
                right = std::max(right, x);
            }
        }
    }
    check(left < right && left > 0 && std::abs(left + right - bitmap.pixelsWide) <= 8,
          "the rendered error text has equal margins");
    auto reconnect = (NSButton *)findControl(app->root, @"reconnectButton");
    check(reconnect && !reconnect.hiddenOrHasHiddenAncestor && [reconnect.title isEqual:@"Reconnect"],
          "a disconnected library offers Reconnect");
    auto editButton = (NSButton *)findControl(app->root, @"editConnectionButton");
    check(editButton && !editButton.hiddenOrHasHiddenAncestor, "a disconnected library offers Edit Connection");
    NSRect buttonFrame = [reconnect convertRect:reconnect.bounds toView:nil];
    NSRect editFrame = [editButton convertRect:editButton.bounds toView:nil];
    NSRect buttons = NSUnionRect(buttonFrame, editFrame);
    check(NSMaxX(buttonFrame) < NSMinX(editFrame) && NSMaxY(buttons) < NSMinY(messageFrame) &&
              std::abs(NSMidX(buttons) - NSMidX(bar)) < 1,
          "Reconnect and Edit Connection are centered below the error");
    click(reconnect, NSMakePoint(NSMidX(reconnect.bounds), NSMidY(reconnect.bounds)));
    check(app->pendingRemote == failed && reconnect.hidden && editButton.hidden && !message.hidden &&
              [message.stringValue containsString:@"Connecting"],
          "Reconnect retries the selected server and hides the button during the attempt");
    waitFor(app, "button retry completes", ^bool {
        return !app->pendingRemote;
    });
    check(!reconnect.hidden && offline(1) && app->activeRemote == failed && app->remoteTabs.count == 1,
          "failed retry restores Reconnect on the same tab");
    [app->window layoutIfNeeded];
    click(editButton, NSMakePoint(NSMidX(editButton.bounds), NSMidY(editButton.bounds)));
    check(showsEntireMessage((NSTextField *)field(@"message")),
          "expanded server errors fit the connection sheet");
    check([field(@"password").stringValue isEqual:@"test-only"], "failed connection remains editable");
    toggle(0);
    type(@"password", @"");
    finish(@"apply");
    check([[appkit::RemoteConnections() firstObject][@"password"] length] == 0 && !app->remoteTabs.count,
          "save credentials without connecting");
    check(message.hidden && reconnect.hidden && !app->sidebar.hiddenOrHasHiddenAncestor &&
              !app->tracks.hiddenOrHasHiddenAncestor,
          "returning to Local restores the library panes");
    openEditor();
    press(@"remove");
    respond(app->window.attachedSheet, NSAlertSecondButtonReturn);
    check(list().numberOfRows == 1, "cancel deletion keeps the connection");
    press(@"remove");
    respond(app->window.attachedSheet, NSAlertFirstButtonReturn);
    check(list().numberOfRows == 0 && !field(@"host").enabled, "removing the last row clears the editor");
    finish(@"apply");
    check(![appkit::RemoteConnections() count], "apply removes the saved connection");

    auto configure = [&](NSString *name, const char *portKey, const char *passwordKey) {
        type(@"name", name);
        type(@"host", @"127.0.0.1");
        type(@"password", Text(getenv(passwordKey)));
        type(@"ws", Text(getenv(portKey)));
        check([field(@"password").stringValue isEqual:Text(getenv(passwordKey))],
              "a new connection can be filled in from top to bottom");
    };
    create();
    configure(@"Studio", "APPKIT_TEST_STUDIO_PORT", "APPKIT_TEST_STUDIO_PASSWORD");
    press(@"playback");
    check(!field(@"transcode").enabled && !field(@"bitrate").enabled && !field(@"format").enabled,
          "controlling server playback disables stream settings");
    press(@"new");
    configure(@"studio", "APPKIT_TEST_HOME_PORT", "APPKIT_TEST_HOME_PASSWORD");
    check(!field(@"apply").enabled, "duplicate names disable saving");
    type(@"name", @"Home");
    type(@"http", Text(getenv("APPKIT_TEST_HOME_AUDIO_PORT")));
    check(field(@"transcode").enabled && popup(@"transcode").selectedTag == MC_REMOTE_TRANSCODE_ORIGINAL,
          "new connections default to streaming original files");
    toggle(1);
    select(0);
    check([field(@"name").stringValue isEqual:@"Studio"] &&
              [field(@"password").stringValue isEqual:Text(getenv("APPKIT_TEST_STUDIO_PASSWORD"))],
          "selecting another row preserves edits and keeps credentials separate");
    finish(@"apply");
    waitFor(app, "connect only the checked server", ^bool {
        return !app->pendingRemote && [app browsingRemote] && app->rows.list && !app->sources.empty();
    });
    check(app->remoteTabs.count == 1 && [appkit::RemoteConnections() count] == 2 &&
              app->playback->Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
          "Studio controls its server");
    for (NSString *name in @[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]) {
        app->window.appearance = [NSAppearance appearanceNamed:name];
        for (BOOL bottom : {YES, NO}) {
            [app dockTabsAtBottom:bottom];
            checkLibraryTabs(app);
            if (AppKitSupportsGlass()) {
                [app toggleLiquidGlass:nil];
                checkLibraryTabs(app);
                [app toggleLiquidGlass:nil];
            }
        }
    }
    app->window.appearance = nil;
    /* the test service is writable. exercise the same remote view without write permission. */
    auto writable = app->libraryCapabilities;
    app->libraryCapabilities &= ~MC_LIBRARY_CAPABILITY_WRITE;
    [app newSmartPlaylist:nil];
    check(!app->smartEditor && ![app creationMenu:app->sidebar.globalPlaylistAdd].numberOfItems,
          "remote without WRITE cannot edit either playlist kind");
    app->libraryCapabilities = writable;
    [app newSmartPlaylist:nil];
    waitFor(app, "remote predicate count", ^bool {
        return [findControl(app->window.attachedSheet.contentView, @"smartMessage").stringValue
            hasPrefix:@"0 tracks match"];
    });
    /* retire the same view as a disconnect before the new count can be delivered. */
    [app->smartEditor countMatches];
    [app displayLibrary:std::nullopt];
    check(!app->smartEditor, "disconnect invalidates the counting sheet");
    [app displayLibrary:app->core->GetLibrary()];
    waitFor(app, "remote view reloaded after cancellation", ^bool {
        return !app->window.attachedSheet && !app->rows.pending && !app->sources.empty();
    });
    RemoteTab *studio = app->activeRemote;
    openEditor();
    check(field(@"host").enabled && [field(@"name").stringValue isEqual:@"Studio"], "edit an open connection");
    type(@"name", @"Office");
    finish(@"apply");
    check(app->activeRemote == studio && [[libraryTabs(app) labelForSegment:1] isEqual:@"Office"],
          "renaming an open connection preserves its session and updates the tab");
    openEditor();
    type(@"http", @"7999");
    check(!field(@"password").stringValue.length, "changing a live endpoint clears its password");
    type(@"password", Text(getenv("APPKIT_TEST_STUDIO_PASSWORD")));
    finish(@"apply");
    waitFor(app, "reconnect the edited endpoint", ^bool {
        return !app->pendingRemote && app->activeRemote && app->activeRemote != studio;
    });
    RemoteTab *updated = app->activeRemote;
    check(app->remoteTabs.count == 1, "an edited endpoint replaces its old tab");
    openEditor();
    toggle(1);
    type(@"ws", @"1");
    finish(@"apply");
    waitFor(app, "Home fails alongside Office", ^bool {
        return !app->pendingRemote;
    });
    check(libraryTabs(app).segmentCount == 3 && offline(2) && app->activeRemote == updated &&
              libraryTabs(app).selectedSegment == 1 && app->playbackRemote == updated,
          "a failed tab leaves the active server and playback alone");
    dragLibraryTab(app, 2, 1);
    check([[libraryTabs(app) labelForSegment:1] isEqual:@"Home"] && offline(1) &&
              libraryTabs(app).selectedSegment == 2 && !app->pendingRemote && app->activeRemote == updated &&
              app->playbackRemote == updated,
          "dragging an offline tab moves its badge without retrying or switching libraries");
    dragLibraryTab(app, 1, 2);
    openEditor();
    select(1);
    type(@"ws", Text(getenv("APPKIT_TEST_HOME_PORT")));
    type(@"password", Text(getenv("APPKIT_TEST_HOME_PASSWORD")));
    finish(@"apply");
    waitFor(app, "connect Home", ^bool {
        return !app->pendingRemote && libraryTabs(app).selectedSegment == 2 && app->rows.list;
    });
    check([libraryTabs(app) imageForSegment:2] == ThemeIcon(@"network-live") &&
              [[libraryTabs(app) toolTipForSegment:2] isEqual:@"Home"],
          "correcting the offline server restores its regular icon and tooltip");
    check(app->playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL, "Home streams locally");
    check(libraryTabs(app).segmentCount == 3 && app->remoteTabs.firstObject == updated,
          "both server tabs stay open alongside Local");
    openEditor();
    check([(NSButton *)[list() viewAtColumn:0 row:0 makeIfNecessary:YES] state] &&
              [(NSButton *)[list() viewAtColumn:0 row:1 makeIfNecessary:YES] state],
          "the editor shows both connected servers checked");
    choose(@"transcode", @"Always transcode");
    choose(@"bitrate", @"128 kbps");
    choose(@"format", @"FLAC (lossless)");
    check(field(@"bitrate").hidden, "FLAC has no target bitrate control");
    select(0);
    check(!field(@"bitrate").enabled && popup(@"transcode").selectedTag == MC_REMOTE_TRANSCODE_ORIGINAL,
          "Office keeps its own options");
    select(1);
    check(popup(@"format").selectedTag == MC_REMOTE_TRANSCODER_FLAC && popup(@"bitrate").selectedTag == 128,
          "each draft retains its streaming options");
    finish(@"apply");
    waitFor(app, "Home reconnects after changing encoding", ^bool {
        return !app->pendingRemote && libraryTabs(app).selectedSegment == 2 && app->rows.count == 150 &&
               !app->rows.pending;
    });
    openEditor();
    check(popup(@"format").selectedTag == MC_REMOTE_TRANSCODER_FLAC && popup(@"bitrate").selectedTag == 128,
          "saved stream options reopen with Home");
    finish(@"cancel");
    checkLibraryScrolling(app);

    /* keep Now Playing open across three distinct queues to catch stale rows after a tab switch. */
    auto toggleHomePlayback = [&] {
        openEditor();
        select(1);
        press(@"playback");
        finish(@"apply");
    };
    auto showTab = [&](NSInteger index) {
        libraryTabs(app).selectedSegment = index;
        [app chooseLibrary:libraryTabs(app)];
    };
    auto expectQueue = [&](RemoteTab *controller, size_t count, const char *description) {
        auto destination = controller ? MC_PLAYBACK_DESTINATION_REMOTE : MC_PLAYBACK_DESTINATION_LOCAL;
        waitFor(app, description, ^bool {
            auto status = app->playback->Status();
            return app->showingQueue && !app->dockView.hidden && app->playButton.enabled &&
                   app->playbackRemote == controller && status.destination == destination &&
                   status.availability == MC_PLAYBACK_READY && app->queue && app->queue->Size() == count &&
                   app->tracks.numberOfRows == (NSInteger)count &&
                   (!count || [trackCell(app, @"Title", 0) hasPrefix:@"Song "]);
        });
    };
    RemoteTab *home = app->activeRemote;
    waitFor(app, "Home tracks ready for streaming", ^bool {
        return app->rows.count == 150 && !app->rows.pending;
    });
    check(dropRows(app, app->tracks, [NSIndexSet indexSetWithIndex:0], app->sidebar, appkit::queueRow),
          "streaming adds to the local queue");
    toggleHomePlayback();
    waitFor(app, "Home controls its server", ^bool {
        return app->playbackRemote == home && app->playback->Status().availability == MC_PLAYBACK_READY &&
               app->rows.count == 150 && !app->rows.pending;
    });
    check(dropRows(app, app->tracks, [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(1, 2)], app->sidebar,
                   appkit::queueRow),
          "add two tracks to Home's server queue");
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow] byExtendingSelection:NO];
    expectQueue(home, 2, "Home shows its two server tracks");
    auto reads = test.queueMetadataReads;
    [[app menuForLibraryTab:1] performActionForItemAtIndex:0];
    check(offline(1) && app->playbackRemote == home, "disconnect Office in the background");
    [[app menuForLibraryTab:1] performActionForItemAtIndex:0];
    waitFor(app, "Office reconnects in the background", ^bool {
        return [[libraryTabs(app) labelForSegment:1] isEqual:@"Office"] && !offline(1);
    });
    check(app->playbackRemote == home && test.queueMetadataReads == reads,
        "Office connection changes leave Home's server queue alone");
    check([libraryTabs(app) imageForSegment:2] == ThemeIcon(@"network-server"),
          "Home switches to the server icon when it controls playback");
    [app->muteButton performClick:nil];
    waitFor(app, "Home confirms mute", ^bool {
        return app->muteButton.state == NSControlStateValueOn;
    });
    showTab(1);
    expectQueue(updated, 0, "Office has an independent empty server queue");
    check(!app->muteButton.state, "Office uses its own transport state");
    showTab(0);
    expectQueue(nil, 1, "Local restores the shared streaming queue after visiting Office");
    check(!app->muteButton.state, "muting Home leaves the local player alone");
    showTab(2);
    expectQueue(home, 2, "returning to Home restores its server queue");
    check(app->muteButton.state, "returning to Home restores its mute state");
    [[app menuForLibraryTab:2] performActionForItemAtIndex:0];
    check(app->dockView.hidden && !app->reconnectButton.hidden && !app->playButton.enabled &&
              !app->volume.enabled,
          "a disconnected controller cannot show or operate the local player");
    [[app menuForLibraryTab:2] performActionForItemAtIndex:0];
    expectQueue(home, 2, "reconnecting Home restores the server queue");
    clearQueue(app);
    NSMenu *homeMenu = [app menuForLibraryTab:2];
    NSInteger stream = [homeMenu indexOfItemWithTitle:@"Stream to this computer"];
    check(stream >= 0, "Home offers local streaming in the tab menu");
    [homeMenu performActionForItemAtIndex:stream];
    expectQueue(nil, 1, "turning off server control returns Home to the shared local queue");
    check([libraryTabs(app) imageForSegment:2] == ThemeIcon(@"network-live"),
          "Home switches back to the streaming icon");
    clearQueue(app);
    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow] byExtendingSelection:NO];

    auto tabMenu = [&](CGFloat x) {
        MiddleClick *event = [MiddleClick new];
        event.locationInWindow = [libraryTabs(app) convertPoint:NSMakePoint(x, 13) toView:nil];
        return [libraryTabs(app) menuForEvent:(NSEvent *)event];
    };
    auto editTab = [&](CGFloat x, NSString *name) {
        NSMenu *menu = tabMenu(x);
        NSInteger index = [menu indexOfItemWithTitle:@"Edit Connection…"];
        check(menu && index >= 0, "remote tab menu offers Edit Connection");
        [menu performActionForItemAtIndex:index];
        check([app->window.attachedSheet.title isEqual:@"Remote Libraries"] &&
                  [field(@"name").stringValue isEqual:name],
              "Edit Connection selects the right-clicked connection");
    };
    /* editing the background stream must leave the controlling server selected. */
    libraryTabs(app).selectedSegment = 1;
    [app chooseLibrary:libraryTabs(app)];
    check(app->activeRemote == updated, "Office is selected before editing Home");
    for (NSString *action in @[ @"Control playback on the server", @"Stream to this computer" ]) {
        NSMenu *menu = [app menuForLibraryTab:2];
        NSInteger index = [menu indexOfItemWithTitle:action];
        check(index >= 0, "Home offers the other playback mode");
        [menu performActionForItemAtIndex:index];
        check(app->activeRemote == updated && app->playbackRemote == updated,
              "changing Home's mode leaves Office in control");
    }
    editTab(NSMaxX(libraryTabs(app).bounds) - 70, @"Home");
    choose(@"transcode", @"Original");
    check(!field(@"format").enabled, "turning off transcoding disables the format picker");
    finish(@"apply");
    waitFor(app, "Home reconnects in the background", ^bool {
        return [libraryTabs(app) imageForSegment:2] == ThemeIcon(@"network-live") &&
               [[libraryTabs(app) labelForSegment:2] isEqual:@"Home"] && !app->pendingRemote;
    });
    check(app->activeRemote == updated && app->playbackRemote == updated,
          "changing Home's stream leaves Office selected and in control");
    openEditor();
    select(1);
    choose(@"transcode", @"Transcode unrecognized formats");
    check(popup(@"format").selectedTag == MC_REMOTE_TRANSCODER_FLAC, "Original retains the preferred encoder");
    finish(@"apply");
    waitFor(app, "Home restores its preferred encoder", ^bool {
        return [[libraryTabs(app) labelForSegment:2] isEqual:@"Home"] && !app->pendingRemote;
    });
    libraryTabs(app).selectedSegment = 2;
    [app chooseLibrary:libraryTabs(app)];
    click(libraryTabs(app), NSMakePoint(NSMidX(libraryTabs(app).bounds), 13));
    check(libraryTabs(app).selectedSegment == 1 &&
              app->playback->Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
          "clicking Office restores its playback destination");
    click(libraryTabs(app), NSMakePoint(NSMaxX(libraryTabs(app).bounds) - 70, 13));
    check(libraryTabs(app).segmentCount == 3 && libraryTabs(app).selectedSegment == 2,
          "choosing an open connection focuses the existing tab");
    auto middleClick = [&](CGFloat x) {
        MiddleClick *click = [MiddleClick new];
        click.locationInWindow = [libraryTabs(app) convertPoint:NSMakePoint(x, 13) toView:nil];
        [app->libraryBar otherMouseDown:(NSEvent *)click];
        [app->libraryBar otherMouseUp:(NSEvent *)click];
    };
    middleClick(65);
    check(!app->window.attachedSheet, "middle click never closes Local");
    dragLibraryTab(app, 1, 0);
    NSMenu *localMenu = tabMenu(195);
    check([localMenu itemWithTitle:@"Edit Library…"].action == @selector(librarySettings:) &&
        ![localMenu itemWithTitle:@"Edit Connection…"], "reordered Local still offers local library settings");
    NSMenu *menu = tabMenu(65);
    check([menu itemWithTitle:@"Disconnect"] != nil, "the connected background tab offers Disconnect");
    [menu performActionForItemAtIndex:0];
    check(offline(0) && libraryTabs(app).selectedSegment == 2 && libraryTabs(app).segmentCount == 3,
          "disconnect leaves the background tab open and Home selected");
    editTab(65, @"Office");
    finish(@"apply");
    check(offline(0) && libraryTabs(app).selectedSegment == 2,
          "editing a disconnected tab leaves it offline and keeps Home selected");
    menu = tabMenu(65);
    check([menu itemWithTitle:@"Reconnect"] != nil, "the disconnected tab offers Reconnect");
    [menu performActionForItemAtIndex:0];
    waitFor(app, "reconnect Office without switching away from Home", ^bool {
        return [[libraryTabs(app) labelForSegment:0] isEqual:@"Office"] && !offline(0) &&
               libraryTabs(app).selectedSegment == 2;
    });
    middleClick(65);
    check(app->window.attachedSheet && libraryTabs(app).selectedSegment == 2,
          "middle click asks before closing a reordered background tab without selecting it");
    respond(app->window, NSAlertSecondButtonReturn);
    closeTab(app, 0);
    check(libraryTabs(app).selectedSegment == 2,
          "clicking the moved close button leaves Home selected");
    respond(app->window, NSAlertSecondButtonReturn);
    dragLibraryTab(app, 0, 1);
    check(libraryTabs(app).segmentCount == 3 && libraryTabs(app).selectedSegment == 2,
          "cancel keeps both tabs and leaves Home selected");
    closeTab(app, 1);
    respond(app->window, NSAlertFirstButtonReturn);
    check(libraryTabs(app).segmentCount == 2 && libraryTabs(app).selectedSegment == 1 &&
              [[libraryTabs(app) labelForSegment:1] isEqual:@"Home"] && [app browsingRemote],
          "closing a background tab leaves Home connected");
    closeTab(app, 1);
    respond(app->window, NSAlertFirstButtonReturn);
    check(![app browsingRemote] && libraryTabs(app).segmentCount == 1 &&
              [appkit::RemoteConnections() count] == 2,
          "closing the active tab returns to Local and preserves saved servers");
    openEditor();
    toggle(0);
    toggle(1);
    finish(@"apply");
    waitFor(app, "open both checked tabs", ^bool {
        return app->remoteTabs.count == 2 && !app->pendingRemote && [app browsingRemote];
    });
    openEditor();
    toggle(1);
    finish(@"apply");
    waitFor(app, "unchecking Home leaves Office open", ^bool {
        return app->remoteTabs.count == 1 && !app->pendingRemote;
    });
    click(libraryTabs(app), NSMakePoint(NSMaxX(libraryTabs(app).bounds) - 70, 13));
    waitFor(app, "select Office", ^bool {
        return [app browsingRemote] && !app->pendingRemote && !app->sources.empty();
    });
    checkSettingsMenu(app);
    checkAdvancedSettings(app);
    checkServerSettings(app);
    [app openURI:nil];
    check(app->window.attachedSheet && centered(app->window.attachedSheet, app->window),
          "open audio dialog centers over the library");
    respond(app->window, NSAlertSecondButtonReturn);
    __weak RemoteTab *session = app->activeRemote;
    auto firstSource = std::find_if(app->sourcePaneRows.begin(), app->sourcePaneRows.end(),
                                    [](const auto &row) { return row.kind == SourcePaneRow::Source; });
    check(firstSource != app->sourcePaneRows.end(), "the remote sidebar shows a source");
    NSInteger sourceRow = firstSource - app->sourcePaneRows.begin();
    NSString *sourceTitle = sidebarTitle(app, sourceRow);
    NSInteger count = app->sidebar.numberOfRows;
    test.sidebarReloads = 0;
    [app defaultLocalLibrary:nil];
    check(session && libraryTabs(app).selectedSegment == 0 && libraryTabs(app).segmentCount == 2,
          "browsing Local keeps the remote session alive without selecting Remote");
    check(!appkit::SavedLibraries().selected, "choosing Local saves the library selection");
    for (const auto &entry : app->sourcePaneRows) {
        check(entry.kind != SourcePaneRow::Source && entry.kind != SourcePaneRow::Playlist,
              "switching libraries retires old source and playlist actions immediately");
    }
    check(app->sidebar.numberOfRows == count && [sidebarTitle(app, sourceRow) isEqual:sourceTitle] &&
              ![app tableView:app->sidebar shouldSelectRow:sourceRow],
          "the previous source stays visible and inert while the library loads");
    waitFor(app, "source rows become selectable again", ^bool {
        return !app->sources.empty() && [app tableView:app->sidebar shouldSelectRow:sourceRow];
    });
    check(test.sidebarReloads == 1, "sources and playlists replace the sidebar together");
    check(!app->playbackRemote && app->playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
          "browsing Local restores local playback");
    closeTab(app, 1);
    respond(app->window, NSAlertFirstButtonReturn);
    check(![appkit::OpenRemoteIDs() count], "closing a tab also unchecks it for startup");
    check(!app->remoteTabs.count && !app->playbackRemote &&
              app->playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
          "closing a tab releases its playback destination");
    checkTabPaging(app);
}

static void checkLauncherOverride() {
    NSString *identifier = NSBundle.mainBundle.bundleIdentifier;
    check([identifier isEqual:@"com.musikcube.launcher.test"], "use a separate AppKit test identity");
    NSString *suite = [identifier stringByAppendingPathExtension:NSUUID.UUID.UUIDString];
    NSUserDefaults *defaults = [[NSUserDefaults alloc] initWithSuiteName:suite];
    [defaults setObject:@"terminal" forKey:@"PreferredInterface"];
    [defaults setObject:@"custom" forKey:@"PreferredTerminal"];
    check([AutomaticInterfaceForLaunch(defaults, 0) isEqual:@"terminal"], "a saved interface starts automatically");
    check(!AutomaticInterfaceForLaunch(defaults, NSEventModifierFlagOption), "Option opens the chooser");

    /* close the chooser without launching a player, then start normally. */
    NSUserDefaults *next = [[NSUserDefaults alloc] initWithSuiteName:suite];
    BOOL prompts = !AutomaticInterfaceForLaunch(next, 0);
    BOOL keptTerminal = [[next stringForKey:@"PreferredTerminal"] isEqual:@"custom"];
    [defaults removePersistentDomainForName:suite];
    check(prompts, "closing the Option chooser must leave automatic launch off");
    check(keptTerminal, "resetting automatic launch keeps the preferred terminal");
}

static void checkTerminalArguments() {
    NSString *player = @"/Music & Video/Lee's copy/musikcube";
    NSArray *command = @[ player, @"--launcher-id", @"id" ];
    check([TerminalArguments(@"start --", command) isEqual:@[ @"start", @"--", player, @"--launcher-id", @"id" ]],
          "append the player as one argument even when the path contains spaces");
    check([TerminalArguments(@"-t 'My music' -e {musikcube} --end", command)
              isEqual:@[ @"-t", @"My music", @"-e", player, @"--launcher-id", @"id", @"--end" ]],
          "a placeholder can precede emulator-specific trailing options");
    check([TerminalArguments(@"--title=\"A B\" '' a\\ b $HOME", command)
              isEqual:@[ @"--title=A B", @"", @"a b", @"$HOME", player, @"--launcher-id", @"id" ]],
          "preserve empty arguments, escapes and literal shell syntax");
    check(!TerminalArguments(@"'unfinished", command) && !TerminalArguments(@"-e\\", command),
          "reject incomplete quoting before launching the command");

    /* exercise the document handed to Terminal and iTerm with a literal shell expression. */
    NSString *literal = [player stringByAppendingString:@" $(echo unsafe)"];
    NSError *error = nil;
    NSURL *script = WriteTerminalCommand(@[ @"/usr/bin/printf", @"%s", literal ], &error);
    check(script != nil, "create the terminal command");
    NSPipe *output = [NSPipe pipe];
    NSTask *task = [NSTask new];
    task.executableURL = script;
    task.standardOutput = output;
    check([task launchAndReturnError:&error], "execute the terminal command");
    [task waitUntilExit];
    check([NSFileManager.defaultManager removeItemAtURL:script error:&error], "remove the terminal command");
    NSData *expected = [literal dataUsingEncoding:NSUTF8StringEncoding];
    check(task.terminationStatus == 0 && [output.fileHandleForReading.readDataToEndOfFile isEqual:expected],
          "preserve quotes, spaces and shell syntax in terminal paths");
}

+ (int)checkApplication:(const char *)fixture {
    @autoreleasepool {
        checkLauncherOverride();
        checkTerminalArguments();
        const bool restoreRemote = std::string_view(fixture) == "--restore-remote";
        const bool restoreLocal = std::string_view(fixture) == "--restore-local";
        mouseEvents = [NSMutableArray array];
        NSApplication *application = TestApplication.sharedApplication;
        const bool interactive = [NSProcessInfo.processInfo.environment[@"APPKIT_TEST_INTERACTIVE"] boolValue];
        const auto policy =
            interactive ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyProhibited;
        [application setActivationPolicy:policy];
        check(application.activationPolicy == policy, "set test activation policy");
        if (!interactive) {
            [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidBecomeActiveNotification
                                                            object:application
                                                             queue:nil
                                                        usingBlock:^(NSNotification *) {
                                                            check(false, "background test took focus");
                                                        }];
        }
        [application finishLaunching];
        NSString *summary = @"song count: 2  ·  running time: 1:05";
        check([[TrackResults summaryForCount:2 seconds:65 bytes:0] isEqual:summary],
              "a zero byte total leaves only the song count and running time");
        check([[TrackResults summaryForCount:2 seconds:65
                                       bytes:1] hasPrefix:[summary stringByAppendingString:@"  ·  size: "]],
              "a nonzero total includes the size");
        constexpr auto day = 24 * 60 * 60;
        check([[TrackResults summaryForCount:2 seconds:day - 0.25 bytes:0] hasSuffix:@"running time: 23:59:59"],
              "fractional seconds do not round up to a day");
        check([[TrackResults summaryForCount:2 seconds:day bytes:0] hasSuffix:@"running time: 1d 0h 00m 00s"],
              "a full day resets the hour count");
        check([[TrackResults summaryForCount:2 seconds:7 * day
                                       bytes:0] hasSuffix:@"running time: 1w 0h 00m 00s"],
              "whole weeks omit the empty days field");
        check([[TrackResults summaryForCount:2 seconds:17 * day + 3600 + 65
                                       bytes:0] hasSuffix:@"running time: 2w 3d 1h 01m 05s"],
              "long running times show weeks and remaining days, hours, minutes and seconds");
        TestBrowser *test = [TestBrowser new];
        Browser *app = test;
        NSNotification *launch = [NSNotification notificationWithName:NSApplicationDidFinishLaunchingNotification
            object:application];
        if (std::string_view(fixture) == "--scan-batches") {
            __weak NSWindow *player;
            NSString *frame;
            @autoreleasepool {
                [app applicationDidFinishLaunching:launch];
                checkScanIndicator(app);
                auto music = std::string(getenv("XDG_CONFIG_HOME")) + "/Music";
                check(app->library->SetIndexerPaths(*app->core, { music }) == MC_OK, "seed the scan test");
                waitFor(app, "initial tracks", ^bool {
                    return app->rows.count == 150 && [[libraryTabs(app) toolTipForSegment:0] isEqual:@"Local"];
                });
                checkScanBatches(test);
                checkQueueRefresh(app);
                checkPlaylistRefresh(test);
                player = app->window;
                frame = app->window.stringWithSavedFrame;
            }
            /* drain the close event's autorelease pool before the delegate saves the frame. */
            @autoreleasepool {
                [app->window performClose:nil];
            }
            check(player && !player.visible, "the browser still owns the closed player when saving its frame");
            [app applicationWillTerminate:[NSNotification notificationWithName:NSApplicationWillTerminateNotification
                object:application]];
            check([appkit::Preferences()[@"WindowFrame"] isEqual:frame], "quit saves the closed window's frame");
            return 0;
        }
        [app applicationDidFinishLaunching:launch];
        if (std::string_view(fixture) == "--restore-scans") {
            check(!app->activeLocal && libraryTabs(app).segmentCount == 2, "restore both local tabs");
            libraryTabs(app).selectedSegment = 1;
            [app chooseLibrary:libraryTabs(app)];
            waitFor(app, "the background library scans the new track on startup", ^bool {
                return app->activeLocal && app->tracks.numberOfRows == 151;
            });
            [app defaultLocalLibrary:NSApp.mainMenu];
            waitFor(app, "the default library opted out of the startup scan", ^bool {
                return !app->activeLocal && app->tracks.numberOfRows == 150;
            });
            [app applicationWillTerminate:[NSNotification notificationWithName:NSApplicationWillTerminateNotification
                                                                        object:application]];
            return 0;
        }
        const bool enableDaemon = std::string_view(fixture) == "--enable-daemon";
        if (enableDaemon || std::string_view(fixture) == "--restore-daemon") {
            if (enableDaemon) {
                NSWindow *setup = app->window.attachedSheet;
                check([setup.title isEqual:@"Local Libraries"], "first launch opens local library setup");
                [findControl(setup.contentView, @"cancel") performClick:nil];
                waitFor(app, "close first-use library setup before enabling the daemon", ^bool {
                    return !app->window.attachedSheet;
                });
            }
            NSMenu *menu = [app settingsMenu];
            [menu update];
            NSMenuItem *toggle = [menu itemWithTitle:@"Use Local Daemon"];
            check(toggle.enabled && (toggle.state == NSControlStateValueOn) == !enableDaemon,
                  "restore the saved local library mode");
            if (enableDaemon) {
                [NSApp sendAction:toggle.action to:toggle.target from:toggle];
            }
            waitFor(app, "the local tab controls daemon playback", ^bool {
                return app->daemonTab && app->activeRemote == app->daemonTab && app->library &&
                    app->playback->Status().destination == MC_PLAYBACK_DESTINATION_REMOTE;
            });
            [menu update];
            check(!app->remoteTabs.count && toggle.state == NSControlStateValueOn &&
                      ![menu itemWithTitle:@"Local Server…"].enabled && ![menu itemWithTitle:@"Rescan Library"].enabled,
                  "the daemon owns the local library and server without adding a connection");
            [app librarySettings:nil];
            NSView *editor = app->window.attachedSheet.contentView;
            check(editor && !findControl(editor, @"addPath").enabled && !findControl(editor, @"removePath").enabled,
                "the daemon protects the default library's music folders");
            [findControl(editor, @"new") performClick:nil];
            check(findControl(editor, @"addPath").enabled, "independent local libraries can still manage music folders");
            [findControl(editor, @"cancel") performClick:nil];
            waitFor(app, "close the library editor before changing daemon mode", ^bool {
                return !app->window.attachedSheet;
            });
            if (!enableDaemon) {
                [NSApp sendAction:toggle.action to:toggle.target from:toggle];
                check(!app->daemonTab && !app->activeRemote && app->library &&
                          app->playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
                      "switch back to embedded playback");
            }
            [app applicationWillTerminate:[NSNotification notificationWithName:NSApplicationWillTerminateNotification
                                                                        object:application]];
            return 0;
        }
        NSTableColumn *timeColumn = [app->tracks tableColumnWithIdentifier:@"Time"];
        check([timeColumn.dataCell alignment] == NSTextAlignmentRight &&
                  timeColumn.headerCell.alignment == NSTextAlignmentRight,
              "durations and their column heading align to the right");
        if (restoreRemote || restoreLocal) {
            if (restoreRemote) {
                check(app->menuBarItem.button && app->window.visible,
                      "the icon returns at launch before closing the library");
                check(PeakMeterColorsEnabled(), "peak meter colors survive restart");
                [app togglePeakMeterColors:nil];
            }
            check(app->transportContent.arrangedSubviews.lastObject == app->transportButtons,
                  "the flipped transport layout survives restart");
            if (AppKitSupportsGlass() && restoreRemote) {
                check(!AppKitLiquidGlass() && app->sidebarBackdrop.hidden,
                      "an explicit Liquid Glass opt-out survives restart");
                [app toggleLiquidGlass:nil];
            }
            waitFor(app, "Office starts offline", ^bool {
                return libraryTabs(app).segmentCount == 3 && !app->pendingRemote &&
                       [[libraryTabs(app) toolTipForSegment:1] containsString:@"Offline"] &&
                       libraryTabs(app).selectedSegment == (restoreRemote ? 1 : 2) &&
                       app->dockView.hidden == restoreRemote;
            });
            if (restoreLocal) {
                [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow]
                          byExtendingSelection:NO];
                waitFor(app, "restored queue keeps an unresolved track before Home connects", ^bool {
                    return app->rows.count == 1 && !app->rows.list->Id(0) &&
                           [trackCell(app, @"Library", 0) isEqual:@"offline"] &&
                           [trackCell(app, @"Title", 0) isEqual:@"Disconnected"];
                });
            }
            puts("offline");
            fflush(stdout);
            waitFor(app, "recover Office without clicking its tab", ^bool {
                return libraryTabs(app).segmentCount == 3 &&
                       [[libraryTabs(app) labelForSegment:1] isEqual:@"Office"] &&
                       [[libraryTabs(app) labelForSegment:0] isEqual:@"Home"] &&
                       [libraryTabs(app) imageForSegment:1] == ThemeIcon(@"network-server") &&
                       [libraryTabs(app) imageForSegment:0] == ThemeIcon(@"network-live") &&
                       !app->pendingRemote && app->rows.list && !app->sources.empty();
            });
            check(libraryTabs(app).selectedSegment == (restoreRemote ? 1 : 2) &&
                      [app browsingRemote] == restoreRemote,
                  "background connections preserve the last active tab");
            [app->window layoutIfNeeded];
            if (AppKitSupportsGlass()) {
                checkGlassPanes(app);
            }
            check(app->root.arrangedSubviews.lastObject == app->libraryBar.superview &&
                      NSMinY(app->transport.frame) == NSMaxY(app->libraryBar.superview.frame),
                  "the bottom tab bar restores below playback on restart");
            check(app->dockView.sourcesRight &&
                      NSWidth(app->sideView.frame) < NSWidth(app->tracks.enclosingScrollView.frame),
                  "Sources restores on the right with its own width");
            dragDivider(app, app->summaryPanel.superview);
            if (restoreLocal) {
                waitFor(app, "Home resolves the restored entry without selecting its tab", ^bool {
                    return app->showingQueue && [trackCell(app, @"Library", 0) isEqual:@"Home"] &&
                           [trackCell(app, @"Title", 0) isEqual:@"Song 123"];
                });
                [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow]
                          byExtendingSelection:NO];
            }
            /* switching to the second server after launch must reuse its live session. */
            libraryTabs(app).selectedSegment = 0;
            [app chooseLibrary:libraryTabs(app)];
            waitFor(app, "select Home", ^bool {
                return !app->pendingRemote && libraryTabs(app).selectedSegment == 0 &&
                       app->activeRemote == app->remoteTabs.lastObject;
            });
            app->search.stringValue = @"Song 123";
            [app refresh];
            waitFor(app, "Home has the tone fixture", ^bool {
                return !app->rows.pending && app->rows.count == 1;
            });
            [app->window layoutIfNeeded];
            NSRect genres = app->panes[0].enclosingScrollView.frame;
            NSRect albums = app->panes[2].enclosingScrollView.frame;
            check(NSMinY(genres) > NSMaxY(albums) && NSWidth(genres) == NSWidth(albums),
                  "the nested split under Albums survives restart and switching libraries");
            [app playSelection:nil];
            waitFor(app, "the remote track plays through local output", ^bool {
                auto state = app->playback->State();
                return state && state->stream == MC_PLAYBACK_STREAM_PLAYING;
            });
            check(app->playback->Control(MC_PLAYBACK_STOP) == MC_OK && app->playback->ClearQueue() == MC_OK,
                  "stop remote streaming");

            if (restoreRemote) {
                [app showRemoteLibraries:nil];
                NSWindow *sheet = app->window.attachedSheet;
                auto *mode = (NSPopUpButton *)findControl(sheet.contentView, @"transcode");
                check(mode && mode.selectedTag == MC_REMOTE_TRANSCODE_UNRECOGNIZED,
                      "Home reopens in automatic mode");
                [mode selectItemWithTag:MC_REMOTE_TRANSCODE_ALWAYS];
                [mode sendAction:mode.action to:mode.target];
                [findControl(sheet.contentView, @"apply") performClick:nil];
                waitFor(app, "Home applies always transcode", ^bool {
                    return !app->window.attachedSheet && !app->pendingRemote && app->rows.list &&
                           libraryTabs(app).selectedSegment == 0;
                });
            }
            NSIndexSet *first = [NSIndexSet indexSetWithIndex:0];
            waitFor(app, "Home track ready to queue", ^bool {
                return !app->rows.pending && app->rows.count == 1 &&
                       [trackCell(app, @"Title", 0) isEqual:@"Song 123"];
            });
            check(dropRows(app, app->tracks, first, app->sidebar, appkit::queueRow), "queue Home track");
            if (restoreLocal) {
                [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow]
                          byExtendingSelection:NO];
                check([trackCell(app, @"Library", 0) isEqual:@"Home"], "streaming library name");
            }
            libraryTabs(app).selectedSegment = 2;
            [app chooseLibrary:libraryTabs(app)];
            check(![app browsingRemote] && libraryTabs(app).selectedSegment == 2,
                  "selecting the moved Local tab opens the local library");
            if (restoreLocal) {
                check(app->showingQueue && [trackCell(app, @"Library", 0) isEqual:@"Home"],
                      "switching libraries keeps the queue visible");
                [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::allTracksRow]
                          byExtendingSelection:NO];
                waitFor(app, "matching track in Local", ^bool {
                    return !app->rows.pending && app->rows.count == 1;
                });
                check(dropRows(app, app->tracks, first, app->sidebar, appkit::queueRow), "append Local track");
                [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow]
                          byExtendingSelection:NO];
                waitFor(app, "both tracks have metadata", ^bool {
                    return app->rows.count == 2 && [trackCell(app, @"Title", 0) isEqual:@"Song 123"] &&
                           [trackCell(app, @"Title", 1) isEqual:@"Song 123"];
                });
                check([trackCell(app, @"Library", 1) isEqual:@"Local"],
                      "local and remote copies stay distinct");
                waitFor(app, "Local playlists are available in the queue", ^bool {
                    return !app->playlists.empty();
                });
                NSInteger localPlaylist = -1;
                for (NSInteger row = 0; row < app->sidebar.numberOfRows; ++row) {
                    if ([sidebarTitle(app, row) isEqual:@"Encore"]) {
                        localPlaylist = row;
                    }
                }
                auto both = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)];
                check(localPlaylist >= 0 && !dropRows(app, app->tracks, both, app->sidebar, localPlaylist),
                      "local playlist rejects mixed rows even when titles match");
                check(dropRows(app, app->tracks, [NSIndexSet indexSetWithIndex:1], app->sidebar, localPlaylist),
                      "local playlist accepts the local queue entry");
                waitFor(app, "queue append completes", ^bool {
                    return !app->editing;
                });
                puts("mixed");
                fflush(stdout);
                waitFor(app, "disconnect masks cached metadata for only the unavailable row", ^bool {
                    return [trackCell(app, @"Title", 0) isEqual:@"Disconnected"] &&
                           [trackCell(app, @"Artist", 0) isEqual:@"—"] &&
                           [trackCell(app, @"Library", 0) isEqual:@"Home"] &&
                           [trackCell(app, @"Title", 1) isEqual:@"Song 123"];
                });
                [app->tracks deselectAll:nil];
                checkDisconnectedRow(test, 0);
                check(!rowHasColor(app->tracks, 0, @"surface", 0) &&
                          rowHasColor(app->tracks, 1, @"surfaceAlt", 0),
                      "offline tint leaves the adjacent online row unchanged");
                [app->tracks selectRowIndexes:first byExtendingSelection:NO];
                [app playSelection:nil];
                check([app->activity.lastObject containsString:@"unavailable"],
                      "offline playback explains failure in the log");
                check(dropRows(app, app->tracks, first, app->tracks, 2), "move unavailable row");
                waitFor(app, "offline row follows the move", ^bool {
                    return [trackCell(app, @"Library", 0) isEqual:@"Local"] &&
                           [trackCell(app, @"Title", 1) isEqual:@"Disconnected"];
                });
                puts("disconnected");
                fflush(stdout);
                waitFor(app, "background reconnect restores metadata without changing queue length", ^bool {
                    return app->rows.count == 2 && [trackCell(app, @"Title", 1) isEqual:@"Song 123"] &&
                           [trackCell(app, @"Library", 1) isEqual:@"Home"];
                });
                app->tracks.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Library"
                                                                               ascending:YES] ];
                waitFor(app, "sort identical titles by their own libraries", ^bool {
                    return !app->rows.sorting && [app->rows sourceRow:0] == 1 &&
                           [trackCell(app, @"Library", 0) isEqual:@"Home"] &&
                           [trackCell(app, @"Library", 1) isEqual:@"Local"];
                });
                closeTab(app, 0);
                [app->window endSheet:app->window.attachedSheet returnCode:NSAlertFirstButtonReturn];
                waitFor(app, "explicit disconnect retires Home without dropping its sorted queue entry", ^bool {
                    return !app->window.attachedSheet && app->remoteTabs.count == 1 && app->rows.count == 2 &&
                           !app->rows.sorting && [trackCell(app, @"Title", 0) isEqual:@"Disconnected"] &&
                           [trackCell(app, @"Artist", 0) isEqual:@"—"] &&
                           [trackCell(app, @"Library", 0) isEqual:@"Home"] &&
                           [trackCell(app, @"Title", 1) isEqual:@"Song 123"];
                });
                checkDisconnectedRow(test, 0);
                [app showRemoteLibraries:nil];
                NSView *editor = app->window.attachedSheet.contentView;
                NSTableView *connections = (NSTableView *)findControl(editor, @"connections");
                NSButton *home = [connections viewAtColumn:0 row:1 makeIfNecessary:YES];
                check([home.accessibilityLabel isEqual:@"Connect to Home"] && !home.state,
                      "disconnect keeps the saved server unchecked");
                [home performClick:nil];
                [findControl(editor, @"apply") performClick:nil];
                waitFor(app, "explicit reconnect restores the queued metadata", ^bool {
                    return !app->window.attachedSheet && !app->pendingRemote && [app browsingRemote] &&
                           app->showingQueue && app->rows.count == 2 && !app->rows.sorting &&
                           [trackCell(app, @"Library", 0) isEqual:@"Home"] &&
                           [trackCell(app, @"Title", 0) isEqual:@"Song 123"] &&
                           [trackCell(app, @"Library", 1) isEqual:@"Local"];
                });
                [app->tracks selectRowIndexes:both byExtendingSelection:NO];
                typeInTable(app->tracks, @"\x7f");
                waitFor(app, "multi-delete mixed rows", ^bool {
                    return !app->rows.count;
                });
            }
            [app->window performClose:nil];
            waitFor(app, "close to menu bar works after restart", ^{
                return app->menuBarItem && !app->window.visible;
            });
            [app applicationWillTerminate:[NSNotification
                                              notificationWithName:NSApplicationWillTerminateNotification
                                                            object:application]];
            check(!app->menuBarItem && !app->miniPlayer, "quit removes the status item while hidden");
            return 0;
        }
        check([app->window.title isEqual:@"musikcube"] &&
                  [NSApp.mainMenu.itemArray.firstObject.submenu itemWithTitle:@"Quit musikcube"],
              "the main window and application menu use the musikcube name");
        NSView *trackPane = app->summaryPanel.superview;
        check(NSContainsRect(trackPane.bounds, trackPane.visibleRect) &&
                  NSContainsRect(app->dockView.bounds, app->dockView.visibleRect),
              "the track background and splitters cannot paint over adjacent panes or tabs");
        check(!NSApp.appearance && AppKitLiquidGlass() == AppKitSupportsGlass(),
              "a fresh profile follows the system and enables Liquid Glass where supported");
        if (AppKitSupportsGlass()) {
            checkGlassPanes(app);
            /* exercise the solid layout before switching themes and effects. */
            [app toggleLiquidGlass:nil];
        } else {
            check(app->sidebarBackdrop.hidden, "unsupported systems keep the solid sidebar");
        }
        checkDockIcon();
        checkDocking(app);
        checkLocalLibraries(app, fixture);
        checkConnections(test, interactive);
        NSMenu *settings = [app settingsMenu];
        NSMenuItem *appearance = [settings itemWithTitle:@"Appearance…"];
        NSMenuItem *shortcut = [NSApp.mainMenu.itemArray.firstObject.submenu itemWithTitle:@"Appearance Settings…"];
        check([appearance.keyEquivalent isEqual:@","] && !appearance.submenu &&
                  appearance.action == @selector(showAppearance:) && shortcut.action == appearance.action &&
                  [shortcut.keyEquivalent isEqual:@","],
              "Settings and Command-comma open the same dialog without a submenu");
        check([NSApp sendAction:appearance.action to:appearance.target from:appearance] &&
                  app->settingsPanel.visible && [app->settingsPanel.title isEqual:@"Appearance Settings"],
              "the settings command opens Appearance Settings directly");
        check(centered(app->settingsPanel, app->window), "settings open centered over the library");
        auto closeChoice = (NSButton *)findControl(app->settingsPanel.contentView, @"closeToMenuBar");
        check(closeChoice && !closeChoice.state, "close to menu bar defaults to off");
        check([app->window.delegate windowShouldClose:app->window] && !app->menuBarItem,
              "closing exits normally until the user opts in");
        [closeChoice performClick:nil];
        check(app->menuBarItem.button && app->window.visible, "enabling the setting adds the icon immediately");
        [closeChoice performClick:nil];
        check(!app->menuBarItem && app->window.visible, "disabling the setting removes only the icon");
        [closeChoice performClick:nil];
        checkSettingsMenu(app);
        check(app->appearanceChoice.window == app->settingsPanel, "theme control in settings dialog");
        check(NSApp.appearance == nil && app->appearanceChoice.indexOfSelectedItem == 0,
              "default follows system theme");
        for (NSInteger i : {2, 1, 0}) {
            [app->appearanceChoice selectItemAtIndex:i];
            [NSApp sendAction:app->appearanceChoice.action to:app from:app->appearanceChoice];
            check(i == 0 ? NSApp.appearance == nil
                         : [NSApp.appearance.name
                               isEqual:i == 2 ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua],
                  "toolbar switches appearance");
            if (i) {
                checkPeakMeter(app->spectrumView, i == 2);
            }
        }
        check(app->visualizerChoice.numberOfItems == api::ListVisualizers(*app->core).size(),
              "visualizer selector lists installed providers");
        check(app->sidebar.rowHeight == 26, "source rows match WTL height");
        NSRect searchSlot = [app->sidebar rectOfRow:appkit::searchRow];
        check(NSHeight(searchSlot) == app->sidebar.rowHeight && NSContainsRect(searchSlot, app->search.frame),
              "search occupies one normal sidebar row");
        check([sidebarTitle(app, appkit::searchRow) isEqual:@"Search..."] && app.showsSearchPrompt,
              "the sidebar draws the empty search prompt");
        auto searchFill = [&] {
            NSBitmapImageRep *bitmap = render(app->search, app->search.bounds, ^{
                [app->search drawRect:app->search.bounds];
            });
            return [bitmap colorAtX:bitmap.pixelsWide - 36 y:bitmap.pixelsHigh / 2].alphaComponent;
        };
        check(searchFill() == 0 && !app->search.bezeled, "idle search has no fill or bezel");
        check(NSHeight(app->summaryPanel.frame) == 26 &&
                  std::abs(NSMidY(app->status.frame) - NSMidY(app->summaryPanel.bounds)) <= 0.5,
              "the status readout is centered in the original 26-point strip");
        check(NSHeight(app->transport.frame) == 64, "transport height includes vertical padding");
        auto top = (NSStackView *)app->shuffleButton.superview;
        auto bottom = (NSStackView *)app->playButton.superview;
        check(top.arrangedSubviews.count == 4 && bottom.arrangedSubviews.count == 4 &&
                  top.arrangedSubviews.lastObject == app->visualizerButton,
              "two rows of four transport buttons");
        [app->window layoutIfNeeded];
        NSRect previousTool = NSZeroRect;
        for (NSView *tool in app->libraryBar.arrangedSubviews) {
            if ([tool isKindOfClass:NSButton.class]) {
                check(((NSButton *)tool).action != app->visualizerButton.action,
                      "toolbar does not duplicate the transport visualizer");
                check(((NSButton *)tool).action != @selector(librarySettings:),
                      "toolbar does not duplicate Music Folders in Settings");
                NSRect frame = tool.frame;
                check(NSEqualSizes(frame.size, NSMakeSize(24, 24)),
                      "toolbar buttons draw in equal 24-point squares");
                if (!NSIsEmptyRect(previousTool)) {
                    check(NSMinY(frame) == NSMinY(previousTool) && NSMinX(frame) - NSMaxX(previousTool) == 3,
                          "toolbar buttons align with uniform three-point gaps");
                }
                previousTool = frame;
            }
        }
        /* compare the drawn frames. AppKit can inset the alignment rectangles used by the stacks. */
        CGFloat rowGap = NSMinY([app->shuffleButton convertRect:app->shuffleButton.bounds toView:nil]) -
                         NSMaxY([app->playButton convertRect:app->playButton.bounds toView:nil]);
        for (NSStackView *row in @[ top, bottom ]) {
            CGFloat right = NSMaxX(row.arrangedSubviews.firstObject.frame);
            for (NSUInteger i = 1; i < row.arrangedSubviews.count; ++i) {
                NSRect frame = row.arrangedSubviews[i].frame;
                check(rowGap > 0 && NSMinX(frame) - right == rowGap,
                      "transport buttons have equal horizontal and vertical gaps");
                right = NSMaxX(frame);
            }
        }
        /* exercise AppKit clicks without opening menus or launching the visualizer. a click alone
        must never change a button's state, even when a command fails or is still pending. */
        for (NSView *group in @[ toolbarButton(app, @"equalizerButton").superview, top, bottom ]) {
            for (NSView *view in group.subviews) {
                if (![view isKindOfClass:NSButton.class]) {
                    continue;
                }
                NSButton *button = (NSButton *)view;
                SEL action = button.action;
                button.action = nil;
                [button performClick:nil];
                check(button.state == NSControlStateValueOff && !button.highlighted,
                      [NSString stringWithFormat:@"%@ releases after a click", button.toolTip].UTF8String);
                button.action = action;
            }
        }
        [app->shuffleButton performClick:nil];
        check(!app->shuffleButton.state, "shuffle stays off for an empty queue");
        for (NSString *name in @[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]) {
            app->window.appearance = [NSAppearance appearanceNamed:name];
            checkTransportButton(app, NO);
        }
        app->window.appearance = nil;
        NSMenuItem *audio = [settings itemWithTitle:@"Audio…"];
        check([NSApp sendAction:audio.action to:audio.target from:audio] &&
                  [app->settingsPanel.title isEqual:@"Audio Settings"],
              "Audio opens the audio settings dialog");
        auto deviceConfig = api::ReadOutputConfiguration(*app->core);
        check(api::SelectOutputDevice(*app->core, deviceConfig.selectedDriver, "") == MC_OK, "select system default");
        auto devicePicker = [&]() -> NSPopUpButton * {
            [app configureOutput:nil];
            NSGridView *grid = (NSGridView *)app->settingsPanel.contentView.subviews.firstObject;
            return (NSPopUpButton *)[grid cellAtColumnIndex:1 rowIndex:1].contentView;
        };
        NSPopUpButton *picker = devicePicker();
        check([picker.selectedItem.title isEqual:@"System Default"] &&
                  [picker.selectedItem.representedObject[1] isEqual:@""],
              "default output is displayed explicitly");
        auto concrete = std::find_if(deviceConfig.devices.rbegin(), deviceConfig.devices.rend(),
                                     [](const auto &d) { return !d.id.empty(); });
        check(concrete != deviceConfig.devices.rend(), "test driver has a named device");
        check(api::SelectOutputDevice(*app->core, deviceConfig.selectedDriver, concrete->id) == MC_OK, "pin named device");
        picker = devicePicker();
        check([picker.selectedItem.representedObject[1] isEqual:Text(concrete->id)],
              "named device selected by ID");
        [picker selectItemWithTitle:@"System Default"];
        [NSApp sendAction:picker.action to:app from:picker];
        check(api::ReadOutputConfiguration(*app->core).selectedDevice.id.empty(), "picker restores system default");
        [app plugins:nil];
        check([app->settingsPanel.title isEqual:@"Plugin Settings"], "plugin dialog opens");
        checkPluginSettings(app);
        [app->settingsPanel close];
        [app showActivity:nil];
        check(centered(app->activityPanel, app->window), "activity log centers over the library");
        check(app->activityTable.allowsMultipleSelection &&
                  [app->activityTable respondsToSelector:@selector(copy:)],
              "activity log allows copying multiple messages");
        [app->activityPanel close];
        [toolbarButton(app, @"equalizerButton") performClick:nil];
        check(app->equalizer.window == app->window && app->eqSliders.count == MC_EQUALIZER_BAND_COUNT,
              "equalizer pane opens");
        check(toolbarButton(app, @"equalizerButton").state == NSControlStateValueOn,
              "the Equalizer toolbar button stays on while the pane is open");
        NSView *eqHeading = findView(app->dockView, @"equalizerHeading");
        check(eqHeading && NSMaxY(app->summaryPanel.superview.frame) < NSMinY(eqHeading.superview.frame),
              "the equalizer starts below Tracks");
        check(NSWidth(app->equalizer.frame) == NSWidth(eqHeading.frame),
              "equalizer bands span the available width");
        dragPane(app, eqHeading, NSMakePoint(-40, 160));
        check(app->equalizer.window == app->floating[@"equalizer"], "the equalizer floats with its controls");
        check(toolbarButton(app, @"equalizerButton").state == NSControlStateValueOn,
              "the Equalizer toolbar button stays on while floating");
        [app->floating[@"equalizer"] close];
        check(app->equalizer.window == app->window, "closing the equalizer panel returns its controls");
        [app->eqPreset selectItemAtIndex:2];
        [NSApp sendAction:app->eqPreset.action to:app from:app->eqPreset];
        check(api::ReadEqualizer(*app->core)->bands[0].gain > 4, "preset updates DSP");
        [toolbarButton(app, @"equalizerButton") performClick:nil];
        check(!app->equalizer, "equalizer pane closes");
        check(toolbarButton(app, @"equalizerButton").state == NSControlStateValueOff,
              "closing the equalizer releases its toolbar button");
        check(app->core && app->library, "local library opens");
        check(app->library->SetIndexerPaths(*app->core, { fixture }) == MC_OK, "schedule initial scan");
        waitFor(app, "150 indexed tracks", ^{
            return app->tracks.numberOfRows == 150;
        });
        [app->window layoutIfNeeded];
        for (NSTableView *table in [app->panes arrayByAddingObject:app->tracks]) {
            NSInteger column = table == app->tracks ? [table columnWithIdentifier:@"Title"] : 0;
            NSRect row = [table rectOfRow:0];
            NSRect frame = [table frameOfCellAtColumn:column row:0];
            NSTextFieldCell *cell = [table.tableColumns[column].dataCell copy];
            cell.stringValue = @"Track 12";
            check(NSMidY(frame) == NSMidY(row), "list cells are centered in the painted row");
            check(NSHeight(frame) >= ceil(cell.cellSize.height) + 6,
                  "track and category rows leave three points above and below the text");
        }
        checkLoadingRows(test);
        auto waitForKey = [&](NSWindow *window) {
            waitFor(app, "window receives key status", ^{
                NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny
                                                    untilDate:nil
                                                       inMode:NSDefaultRunLoopMode
                                                      dequeue:YES];
                if (event) {
                    [NSApp sendEvent:event];
                }
                return window.keyWindow;
            });
        };
        if (interactive) {
            [application activate];
            [app->window makeKeyAndOrderFront:nil];
            waitForKey(app->window);
        }
        auto checkPaneBorders = [&] {
            for (NSTableView *list in
                 @[ app->tracks, app->sidebar, app->panes[0], app->panes[1], app->panes[2] ]) {
                NSScrollView *scroll = list.enclosingScrollView;
                check(scroll.borderType == NSNoBorder, "library panes have no outer border");
                check(list.focusRingType == NSFocusRingTypeNone &&
                          scroll.focusRingType == NSFocusRingTypeNone && scroll.layer.borderWidth == 0,
                      "keyboard focus leaves the library panes without a highlighted border");
            }
        };
        for (NSView *target in @[ app->tracks, app->panes[1], app->sidebar, app->search, app->tracks ]) {
            check([app->window makeFirstResponder:target], "focus moves to requested control");
            if (!interactive) {
                /* exercise window activation without taking keyboard focus from the desktop. */
                [NSNotificationCenter.defaultCenter postNotificationName:NSWindowDidBecomeKeyNotification
                                                                  object:app->window];
            }
            checkPaneBorders();
        }
        if (interactive) {
            NSWindow *other = [[NSWindow alloc] initWithContentRect:NSMakeRect(100, 100, 200, 100)
                                                          styleMask:NSWindowStyleMaskTitled
                                                            backing:NSBackingStoreBuffered
                                                              defer:NO];
            [other makeKeyAndOrderFront:nil];
            waitForKey(other);
            checkPaneBorders();
            [app->window makeKeyAndOrderFront:nil];
            waitForKey(app->window);
            [other orderOut:nil];
            checkPaneBorders();
        } else {
            check(!application.active && !app->window.keyWindow && app->window.alphaValue == 0 &&
                      app->window.ignoresMouseEvents,
                  "library stays in the background");
        }
        auto rowHeightOnScreen = [&] {
            return NSHeight([app->tracks convertRect:[app->tracks rectOfRow:0] toView:nil]);
        };
        auto checkEdges = [&] {
            NSRect viewport = [app->window contentRectForFrameRect:app->window.frame];
            NSRect transport =
                [app->window convertRectToScreen:[app->transport convertRect:app->transport.bounds toView:nil]];
            NSView *toolbar = app->root.arrangedSubviews.firstObject;
            NSRect tools = [app->window convertRectToScreen:[toolbar convertRect:toolbar.bounds toView:nil]];
            NSView *list = app->tracks.enclosingScrollView;
            NSRect listFrame = [app->window convertRectToScreen:[list convertRect:list.bounds toView:nil]];
            check(NSContainsRect(NSInsetRect(viewport, -1, -1), listFrame) &&
                      NSMinY(listFrame) >= NSMaxY(transport) - 1,
                  "track viewport stays above transport");
            check(std::abs(NSMinX(transport) - NSMinX(viewport)) <= 1 &&
                      std::abs(NSMinY(transport) - NSMinY(viewport)) <= 1 &&
                      std::abs(NSMaxX(transport) - NSMaxX(viewport)) <= 1 &&
                      std::abs(NSMaxY(tools) - NSMaxY(viewport)) <= 1,
                  "transport and toolbar fit physical window");
        };
        auto zoomKey = [&](NSString *key) {
            NSEvent *event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                              location:NSZeroPoint
                                         modifierFlags:NSEventModifierFlagCommand
                                             timestamp:0
                                          windowNumber:app->window.windowNumber
                                               context:nil
                                            characters:key
                           charactersIgnoringModifiers:key
                                             isARepeat:NO
                                               keyCode:0];
            check([NSApp.mainMenu performKeyEquivalent:event], "zoom shortcut handled");
            [app->window layoutIfNeeded];
            checkEdges();
        };
        CGFloat actualWidth = NSWidth(app->window.frame);
        CGFloat actualHeight = rowHeightOnScreen();
        zoomKey(@"+");
        check(NSWidth(app->window.frame) > actualWidth + 1, "zoom enlarges window");
        check(rowHeightOnScreen() > actualHeight + 1, "zoom in enlarges track rows");
        zoomKey(@"-");
        zoomKey(@"-");
        check(NSWidth(app->window.frame) < actualWidth - 1, "zoom shrinks window");
        check(rowHeightOnScreen() < actualHeight - 1, "zoom out shrinks track rows");
        zoomKey(@"0");
        check(std::abs(rowHeightOnScreen() - actualHeight) < 0.01, "actual size restores track rows");
        check(std::abs(NSWidth(app->window.frame) - actualWidth) <= 1, "actual size restores window width");
        NSRect originalWindow = app->window.frame;
        for (int step = 0; step < 5; ++step) {
            zoomKey(@"+");
        }
        NSRect resized = app->window.frame;
        resized.size.width -= 80;
        resized.size.height -= 40;
        [app->window setFrame:resized display:YES];
        [app->window layoutIfNeeded];
        checkEdges();
        for (int step = 0; step < 8; ++step) {
            zoomKey(@"-");
        }
        zoomKey(@"0");
        [app->window setFrame:originalWindow display:YES];
        [app->window layoutIfNeeded];
        checkEdges();
        auto volumeFrame = [app->volumePercent convertRect:app->volumePercent.bounds toView:app->root];
        auto bold = [](NSTextField *field, NSString *part) {
            auto index = [field.stringValue rangeOfString:part].location;
            NSFont *font = [field.attributedStringValue attribute:NSFontAttributeName
                                                          atIndex:index
                                                   effectiveRange:nil];
            return [NSFontManager.sharedFontManager traitsOfFont:font] & NSBoldFontMask;
        };
        auto songFrame = [app->song convertRect:app->song.bounds toView:app->root];
        check([app->song.stringValue isEqual:@"nothing playing"] && !bold(app->song, @"nothing playing") &&
                  app->credits.hidden && std::abs(NSMidY(songFrame) - NSMidY(volumeFrame)) <= 1,
              "idle transport centers the title beside the volume controls");
        [app displayTrack:MC_PLAYBACK_STOPPED stream:MC_PLAYBACK_STREAM_BUFFERING];
        [app->window layoutIfNeeded];
        auto titleY = [&] { return NSMidY([app->song convertRect:app->song.bounds toView:app->transport]); };
        auto pendingTitleY = titleY();
        check([app->song.stringValue isEqual:@"Loading…"] && !app->credits.hidden &&
                  !app->credits.stringValue.length,
              "loading reserves the credits line before metadata arrives");
        [app displayTrack:MC_PLAYBACK_PLAYING stream:MC_PLAYBACK_STREAM_PLAYING];
        check([app->song.stringValue isEqual:@"Loading…"], "late metadata does not flash the idle title");
        [app displayTrack:MC_PLAYBACK_STOPPED stream:MC_PLAYBACK_STREAM_OPEN_FAILED];
        check([app->song.stringValue isEqual:@"nothing playing"], "failed open clears loading");
        NSSlider *volume = app->volume;
        double savedVolume = volume.doubleValue;
        volume.doubleValue = volume.maxValue;
        check([app->window makeFirstResponder:volume] && volume.focusRingType == NSFocusRingTypeNone,
              "full volume accepts keyboard focus without the native slider ring");
        NSBitmapImageRep *fullVolume = render(volume, volume.bounds, ^{
            [volume drawRect:volume.bounds];
        });
        /* vary native knob metrics without resizing the view, then repaint just AppKit's narrow track. */
        NSControlSize size = volume.controlSize;
        NSBitmapImageRep *partial = render(volume, volume.bounds, ^{
            volume.controlSize = NSControlSizeLarge;
            [volume drawRect:volume.bounds];
            volume.controlSize = size;
            NSRect strip = NSInsetRect(volume.bounds, 0, (NSHeight(volume.bounds) - 4) / 2);
            [NSBezierPath clipRect:strip];
            [volume drawRect:strip];
        });
        for (NSInteger x = 0; x < fullVolume.pixelsWide / 2; ++x) {
            for (NSInteger y = 0; y < fullVolume.pixelsHigh; ++y) {
                check(matchesColor([partial colorAtX:x y:y], [fullVolume colorAtX:x y:y]),
                      "a partial volume redraw keeps the left edge identical to a full redraw");
            }
        }
        [volume.effectiveAppearance performAsCurrentDrawingAppearance:^{
            check(matchesColor([fullVolume colorAtX:5 y:fullVolume.pixelsHigh / 2], ThemeColor(@"background")),
                  "the left edge of the focused volume slider is clear at full volume");
        }];
        volume.doubleValue = savedVolume;
        [app->window makeFirstResponder:app->tracks];
        auto *volumeGroup = (NSStackView *)app->volume.superview;
        auto *label = (NSTextField *)volumeGroup.arrangedSubviews.firstObject;
        auto labelFrame = [label convertRect:label.bounds toView:app->transport];
        auto sliderFrame = [app->volume convertRect:app->volume.bounds toView:app->transport];
        check(std::abs(NSWidth([label alignmentRectForFrame:labelFrame]) - label.intrinsicContentSize.width) <
                      1 &&
                  std::abs(NSMinX([app->volume alignmentRectForFrame:sliderFrame]) -
                           NSMaxX([label alignmentRectForFrame:labelFrame]) - 5) < 1,
              "volume caption sits beside its slider");
        auto *previous = ((NSStackView *)app->playButton.superview).arrangedSubviews.firstObject;
        check(NSMinX([previous convertRect:previous.bounds toView:app->transport]) >= 12,
              "previous button clears the rounded window corner");
        auto durationFrame = [app->durationLabel convertRect:app->durationLabel.bounds toView:app->root];
        auto *display = app->transportContent.arrangedSubviews.lastObject;
        check(std::abs(NSWidth(app->transport.bounds) - NSMaxX(display.frame) - 12) <= 1,
              "readout has the same outer inset as playback buttons");
        check(std::abs(NSMinX(display.frame) -
                       NSMaxX(app->transportContent.arrangedSubviews.firstObject.frame) - 12) <= 1,
              "button group has breathing room before the readout when artwork is hidden");
        check(std::abs(NSMaxX(volumeFrame) - NSMaxX(durationFrame)) <= 1 &&
                  NSMinY(volumeFrame) > NSMinY(durationFrame),
              "volume sits above the right end of the timeline");
        check(std::abs(NSWidth(app->sidebar.enclosingScrollView.frame) / NSWidth(app->root.bounds) - 0.17) <
                  0.02,
              "default sidebar uses seventeen percent of the window");
        check(app->sidebar.headerView == nil, "Library opens the sidebar");
        NSRect selectedRow = [app->sidebar rectOfRow:app->sidebar.selectedRow];
        NSBitmapImageRep *stripe = [app->sidebar bitmapImageRepForCachingDisplayInRect:selectedRow];
        [app->sidebar cacheDisplayInRect:selectedRow toBitmapImageRep:stripe];
        NSInteger middle = stripe.pixelsHigh / 2;
        NSColor *accent = [stripe colorAtX:0 y:middle];
        check([accent isEqual:[stripe colorAtX:11 y:middle]] && ![accent isEqual:[stripe colorAtX:12 y:middle]],
              "the source selection band spans exactly 12 display pixels");
        captureWindow(app->window, getenv("APPKIT_WINDOW_PNG"), interactive);
        [app resetLayout:nil];
        [app->window layoutIfNeeded];
        NSSize playSize = app->playButton.frame.size;
        NSSize shuffleSize = app->shuffleButton.frame.size;
        for (NSInteger dock : {0, 1, 0}) {
            CGFloat width = NSWidth(app->sideView.frame);
            [app dockSourcesOnRight:dock];
            [app->window layoutIfNeeded];
            check(app->dockView.sourcesRight == dock && std::abs(NSWidth(app->sideView.frame) - width) <= 1,
                  "moving Sources between docks preserves its width");
            dragDivider(app, dock ? app->summaryPanel.superview : app->sideView);
            check(dock ? NSWidth(app->sideView.frame) < width : NSWidth(app->sideView.frame) > width,
                  "dragging the divider resizes Sources on either side");
            NSRect field = [app->search convertRect:app->search.bounds toView:app->dockView];
            CGFloat leftEdge = dock ? NSMaxX(app->summaryPanel.superview.frame) : NSMinX(app->dockView.bounds);
            CGFloat rightEdge = dock ? NSMaxX(app->dockView.bounds) : NSMinX(app->summaryPanel.superview.frame);
            check(std::abs((NSMinX(field) - leftEdge) - (rightEdge - NSMaxX(field))) <= 1,
                  "search margins include the blank splitter on either dock");
            check(NSEqualSizes(app->playButton.frame.size, playSize) &&
                      NSEqualSizes(app->shuffleButton.frame.size, shuffleSize),
                  "resizing Sources leaves both transport rows unchanged");
        }
        dragDivider(app, app->panes[0].enclosingScrollView, false);
        dragDivider(app, app->panes[0].enclosingScrollView);
        NSScrollView *scroll = app->tracks.enclosingScrollView;
        check(scroll.autohidesScrollers, "tracks hide the horizontal scrollbar when columns fit");
        NSTableColumn *title = [app->tracks tableColumnWithIdentifier:@"Title"];
        std::vector<CGFloat> savedWidths;
        for (NSTableColumn *column in app->tracks.tableColumns) {
            savedWidths.push_back(column.width);
            column.width = column.minWidth;
        }
        [scroll tile];
        check(NSWidth(app->tracks.frame) <= NSWidth(scroll.contentView.bounds) + 1,
              "fitting columns have no horizontal scroll range");
        check(!scroll.hasHorizontalScroller || scroll.horizontalScroller.hidden,
              "fitting columns hide the scrollbar");
        title.width = NSWidth(scroll.contentView.bounds) + 100;

        [scroll tile];
        waitFor(app, "wide columns remain horizontally scrollable", ^{
            return NSWidth(app->tracks.frame) > NSWidth(scroll.contentView.bounds);
        });
        [scroll mouseEntered:[NSEvent enterExitEventWithType:NSEventTypeMouseEntered
                                                    location:NSZeroPoint
                                               modifierFlags:0
                                                   timestamp:0
                                                windowNumber:app->window.windowNumber
                                                     context:nil
                                                 eventNumber:0
                                              trackingNumber:0
                                                    userData:nullptr]];
        check(scroll.hasHorizontalScroller, "pointer enables overflowing track scrollbar");
        [scroll mouseExited:[NSEvent enterExitEventWithType:NSEventTypeMouseExited
                                                   location:NSZeroPoint
                                              modifierFlags:0
                                                  timestamp:0
                                               windowNumber:app->window.windowNumber
                                                    context:nil
                                                eventNumber:1
                                             trackingNumber:0
                                                   userData:nullptr]];
        check(!scroll.hasHorizontalScroller, "overflowing track scrollbar disappears after pointer exits");
        for (NSUInteger i = 0; i < savedWidths.size(); ++i) {
            app->tracks.tableColumns[i].width = savedWidths[i];
        }
        [app->tracks scrollRowToVisible:149];
        [app->rows updateViewport];
        waitFor(app, "last visible track has metadata", ^{
            return (bool)[app->rows trackAtRow:149];
        });
        check(app->tracks.visibleRect.size.height > 40, "tracks visible");
        for (NSTableView *table in app->panes) {
            NSSize size = table.enclosingScrollView.contentView.visibleRect.size;
            check(size.width >= 100 && size.height >= 60 && table.headerView.visibleRect.size.height >= 12,
                  "visible category box with heading and rows");
        }
        [app dockSourcesOnRight:NO];
        [app->window layoutIfNeeded];
        auto frame = ^(NSView *v) {
            return [v convertRect:v.bounds toView:nil];
        };
        check(std::abs(NSMinY(frame(app->transport)) - NSMinY(frame(app->root))) < 1,
              "transport starts at the bottom edge even with an old top docking preference");
        check(NSMaxX(frame(app->sidebar)) <= NSMinX(frame(app->tracks)) + 1, "sources left of tracks");
        check(NSMinY(frame(app->panes[0].enclosingScrollView)) >= NSMaxY(frame(app->summaryPanel)) - 1,
              "categories above summary");
        check(NSMinY(frame(app->summaryPanel)) >= NSMaxY(frame(app->tracks.enclosingScrollView)) - 1,
              "summary above tracks");
        check(NSMaxY(frame(app->transport)) <= NSMinY(frame(app->tracks.enclosingScrollView)) + 1,
              "playback below tracks");
        check(NSWidth(app->seek.frame) > NSWidth(app->root.bounds) / 3, "seek spans the playback strip");
        [app floatPane:@"category1" at:NSMakePoint(200, 500)];
        check(app->panes[1].window == app->floating[@"category1"], "category floats with its original table");
        [app->floating[@"category1"] close];
        check(app->panes[1].window == app->window, "closing floating category redocks it");

        for (NSTableView *table in app->panes) {
            NSTableColumn *column = table.tableColumns.firstObject;
            NSTextFieldCell *cell = [NSTextFieldCell new];
            [app tableView:table willDisplayCell:cell forTableColumn:column row:0];
            check([NSFontManager.sharedFontManager traitsOfFont:cell.font] & NSBoldFontMask,
                  "each category's All row is bold");
            [app tableView:table willDisplayCell:cell forTableColumn:column row:1];
            check(!([NSFontManager.sharedFontManager traitsOfFont:cell.font] & NSBoldFontMask),
                  "a reused category cell returns to regular weight");
        }

        NSTableView *artists = app->panes[1];
        waitFor(app, "individual artists are available", ^bool {
            return artists.numberOfRows > 2;
        });
        check(!artists.numberOfSelectedRows, "the initial list has no selected artist");
        [app->window layoutIfNeeded];
        NSPoint headingPoint =
            NSMakePoint(NSMidX(artists.headerView.visibleRect), NSMidY(artists.headerView.visibleRect));
        click(artists.headerView, headingPoint);
        check(!artists.window.attachedSheet && artists.window.firstResponder == artists,
              "clicking a category heading focuses inline filtering without a dialog");
        for (NSInteger index : {1, 2, 3, 0}) {
            [app->appearanceChoice selectItemAtIndex:index];
            [NSApp sendAction:app->appearanceChoice.action to:app from:app->appearanceChoice];
            check(rowHasColor(artists, 0, @"surface", 0), "All Artists stays unhighlighted");
            check(rowHasColor(artists, 1, @"surface", 0), "unselected categories use the theme surface");
            check(rowHasColor(app->tracks, 1, @"surfaceAlt", 0), "alternate tracks use the theme surface");
        }
        checkCategoryFiltering(app);
        auto extendSelection = [&](NSUInteger row) {
            [artists selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:YES];
        };
        [artists selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
        extendSelection(2);
        check(artists.numberOfSelectedRows == 2 && [artists isRowSelected:1] && [artists isRowSelected:2],
              "a second artist can join the selection");
        waitFor(app, "both artists filter the track list", ^bool {
            return app->tracks.numberOfRows == 2;
        });
        check(rowHasColor(artists, 1, @"selection", 0), "a selected artist uses the theme selection");
        extendSelection(0);
        check(!artists.numberOfSelectedRows, "adding All Artists clears every selection");
        waitFor(app, "All Artists removes the artist filter", ^bool {
            return app->tracks.numberOfRows == 150;
        });
        typeInTable(artists, @"\uf701", NSEventModifierFlagFunction | NSEventModifierFlagNumericPad, 125);
        check([artists isRowSelected:1], "Down reaches the first artist after resetting the list");
        [artists deselectRow:1];
        check(!artists.numberOfSelectedRows, "clearing the last artist keeps All Artists deselected");

        app->search.stringValue = @"Song 000";
        [app refresh];
        NSArray *unknown = @[ @"[unknown genre]", @"[unknown artist]", @"[unknown album]" ];
        for (NSUInteger i = 0; i < app->panes.count; ++i) {
            NSTableView *table = app->panes[i];
            waitFor(app, "the track without tags has one entry per category", ^bool {
                return table.numberOfRows == 2 && app->categoryStates[i].pages.count(0);
            });
            NSString *label = [app tableView:table
                   objectValueForTableColumn:table.tableColumns.firstObject
                                         row:1];
            check([label isEqual:unknown[i]], "a blank category shows its specific unknown label");
        }
        app->search.stringValue = @"Song 123";
        [app refresh];
        waitFor(app, "search finds exactly one track", ^{
            return app->tracks.numberOfRows == 1;
        });
        waitFor(app, "filtered title matches", ^{
            return [[app tableView:app->tracks
                       objectValueForTableColumn:[app->tracks tableColumnWithIdentifier:@"Title"]
                                             row:0] isEqual:@"Song 123"] == YES;
        });
        waitFor(app, "filtered album is available", ^bool {
            return app->panes[2].numberOfRows == 2 && !app->categoryStates[2].pages.empty();
        });
        check(app->playback->ClearQueue() == MC_OK, "clear queue for category drop");
        check(dropRows(app, app->panes[2], [NSIndexSet indexSetWithIndex:1], app->sidebar, appkit::queueRow),
              "drop the filtered album onto Now Playing");
        waitFor(app, "album drop respects the search and leaves the library visible", ^bool {
            auto current = app->playback->Queue();
            return !app->showingQueue && current && current->Size() == 1 &&
                   current->Tracks().Id(0) == app->rows.list->Id(0);
        });
        NSTableColumn *ratingColumn = [app->tracks tableColumnWithIdentifier:@"Rating"];
        auto ratingText = ^NSString * {
            return [app tableView:app->tracks objectValueForTableColumn:ratingColumn row:0];
        };
        check([ratingText() isEqual:@"•••••"], "unrated track displays five bullets");
        NSInteger columnIndex = [app->tracks columnWithIdentifier:@"Rating"];
        [app->tracks scrollColumnToVisible:columnIndex];
        NSRect ratingFrame = [app->tracks frameOfCellAtColumn:columnIndex row:0];
        auto clickThird = [&] {
            NSPoint point = NSMakePoint(NSMinX(ratingFrame) + 2.5 * std::min(14., NSWidth(ratingFrame) / 5),
                                        NSMidY(ratingFrame));
            NSEvent *click = [NSEvent mouseEventWithType:NSEventTypeLeftMouseDown
                                                location:[app->tracks convertPoint:point toView:nil]
                                           modifierFlags:0
                                               timestamp:0
                                            windowNumber:app->window.windowNumber
                                                 context:nil
                                             eventNumber:0
                                              clickCount:1
                                                pressure:1];
            [app->tracks mouseDown:click];
        };
        clickThird();
        waitFor(app, "click third slot sets three stars", ^{
            return [ratingText() isEqual:@"★★★••"];
        });
        clickThird();
        waitFor(app, "click current rating clears it", ^{
            return [ratingText() isEqual:@"•••••"];
        });
        auto output = api::ReadOutputConfiguration(*app->core);
        auto silent = std::find_if(output.drivers.begin(), output.drivers.end(), [](auto &name) {
            return [Text(name) localizedCaseInsensitiveContainsString:@"null"];
        });
        check(output.drivers.size() == 1 && silent != output.drivers.end() &&
                  api::SelectOutputDriver(*app->core, *silent) == MC_OK && api::ReloadOutput(*app->core) == MC_OK,
              "silent playback device");
        auto pixels = ^NSData * {
            NSView *v = app->spectrumView;
            NSBitmapImageRep *bitmap = [v bitmapImageRepForCachingDisplayInRect:v.bounds];
            [v cacheDisplayInRect:v.bounds toBitmapImageRep:bitmap];
            return [NSData dataWithBytes:bitmap.bitmapData length:bitmap.bytesPerRow * bitmap.pixelsHigh];
        };
        auto timelineY = [&] {
            [app->window layoutIfNeeded];
            return NSMidY([app->seek convertRect:app->seek.bounds toView:app->transport]);
        };
        auto idleTimelineY = timelineY();
        NSData *idle = pixels();
        [app->playButton performClick:nil];
        waitFor(app, "PCM tone changes analyzer pixels", ^{
            return app->spectrumTimer && ![pixels() isEqual:idle];
        });

        checkMenuBarPlayer(app);

        auto obscure = [&](BOOL obscured) {
            test.obscured = obscured;
            [NSNotificationCenter.defaultCenter postNotificationName:NSWindowDidChangeOcclusionStateNotification
                                                              object:app->window];
        };
        obscure(YES);
        check(!app->spectrumTimer && !app->spectrumCapturing && [pixels() isEqual:idle],
              "covering the window suspends and clears the analyzer");
        obscure(NO);
        waitFor(app, "uncovering resumes the analyzer during playback", ^{
            return app->spectrumCapturing && app->spectrumTimer && ![pixels() isEqual:idle];
        });
        waitFor(app, "elapsed time and seek slider advance during playback", ^{
            return app->seek.doubleValue >= 1 && ![app->clockLabel.stringValue isEqual:@"0:00"];
        });
        check(app->playButton.state && app->playButton.image == ThemeIcon(@"media-playback-pause"),
              "Play stays highlighted while playing");
        obscure(YES);
        [app->playButton performClick:nil];
        waitFor(app, "Pause keeps the active highlight and shows Play", ^bool {
            return app->playButton.state && app->playButton.image == ThemeIcon(@"media-playback-start");
        });
        obscure(NO);
        check(!app->spectrumTimer && !app->spectrumCapturing,
              "uncovering while paused keeps the analyzer idle");
        [app->playButton performClick:nil];
        waitFor(app, "resume shows an active Pause button", ^bool {
            return app->playButton.state && app->playButton.image == ThemeIcon(@"media-playback-pause");
        });
        waitFor(app, "resuming playback brings the analyzer back", ^{
            return app->spectrumCapturing && ![pixels() isEqual:idle];
        });
        check([app->song.stringValue isEqual:@"now playing Song 123"] && !app->credits.hidden &&
                  [app->credits.stringValue isEqual:@"by Artist 123  from the album Album 12"],
              "active transport shows the title and credits");
        check(std::abs(timelineY() - idleTimelineY) <= 1 && app->credits.window == app->window,
              "showing credits keeps the seek bar in place");
        check(std::abs(titleY() - pendingTitleY) <= 1, "the title stays in place when credits arrive");
        check(!bold(app->song, @"now playing") && bold(app->song, @"Song 123") && !bold(app->credits, @"by") &&
                  bold(app->credits, @"Artist 123") && !bold(app->credits, @"from the album") &&
                  bold(app->credits, @"Album 12"),
              "only the track, artist and album names are bold");
        auto textColor = [](NSTextField *field, NSUInteger index) {
            return [field.attributedStringValue attribute:NSForegroundColorAttributeName
                                                  atIndex:index
                                           effectiveRange:nil];
        };
        for (NSUInteger i = 0; i < app->credits.stringValue.length; ++i) {
            check([textColor(app->credits, i) isEqual:textColor(app->song, 0)],
                  "all credit text uses the same color as the title");
        }
        /* the fixture has no cover. simulate a previous cover while its lookup is outstanding. */
        CGFloat noArtX = NSMinX(display.frame);
        [app displayArtwork:[NSImage imageNamed:NSImageNameFolder]];
        [app->window layoutIfNeeded];
        NSView *slot = app->transportContent.arrangedSubviews[1];
        waitFor(app, "the cover is visible", ^bool {
            return NSWidth(slot.bounds) >= NSHeight(slot.bounds) && NSHeight(slot.bounds) > 0;
        });
        CGFloat withArtX = NSMinX(display.frame);
        check(withArtX > noArtX && app->art.contents, "a cover opens space beside the title");
        [app toggleTransportControls:nil];
        [app->window layoutIfNeeded];
        check(std::abs(NSMinX(slot.frame) - 12) <= 1 &&
                  std::abs(NSMaxX(slot.frame) - NSMinX(display.frame)) <= 1 &&
                  std::abs(NSMinX(app->transportButtons.frame) - NSMaxX(display.frame) - 12) <= 1 &&
                  app->art.contents && app->playButton.state,
              "flipping during playback keeps the cover on the far left and the controls active");
        captureWindow(app->window, getenv("APPKIT_FLIPPED_PNG"), interactive);
        [app toggleTransportControls:nil];
        [app->window layoutIfNeeded];

        /* a track change can retire the old stream before the new track has metadata. */
        [app displayTrack:MC_PLAYBACK_STOPPED stream:MC_PLAYBACK_STREAM_DESTROYED];
        [app updateArt];
        [app->window layoutIfNeeded];
        check(NSMinX(display.frame) == withArtX && !app->art.contents,
              "retiring a stream fades out the image and keeps the frame in place");
        NSBitmapImageRep *outline = [slot bitmapImageRepForCachingDisplayInRect:slot.bounds];
        [slot cacheDisplayInRect:slot.bounds toBitmapImageRep:outline];
        check([outline colorAtX:0 y:outline.pixelsHigh / 2].alphaComponent > 0.9 &&
                  [outline colorAtX:outline.pixelsWide / 2 y:outline.pixelsHigh / 2].alphaComponent < 0.1,
              "the artwork border remains visible around an empty center while loading");
        [app displayTrack:MC_PLAYBACK_STOPPED stream:MC_PLAYBACK_STREAM_BUFFERING];
        [app displayArtwork:[NSImage imageNamed:NSImageNameComputer]];
        [app->window layoutIfNeeded];
        check(NSMinX(display.frame) == withArtX && app->art.contents, "swapping covers preserves layout");
        [app updateArt];
        [app->window layoutIfNeeded];
        check(!app->art.contents && NSMinX(display.frame) == withArtX,
              "a new lookup clears only the image even without a stop event");
        waitFor(app, "missing artwork retracts the cover", ^bool {
            [app->window layoutIfNeeded];
            return !app->art.contents && std::abs(NSMinX(display.frame) - noArtX) <= 1;
        });

        /* the same track can change stream state without a metadata change. */
        [app displayTrack:MC_PLAYBACK_PLAYING stream:MC_PLAYBACK_STREAM_BUFFERING];
        check([app->song.stringValue isEqual:@"loading Song 123"] && bold(app->song, @"Song 123") &&
                  [app->credits.stringValue isEqual:@"by Artist 123  from the album Album 12"],
              "buffering keeps the current title and credits");
        [app displayTrack:MC_PLAYBACK_STOPPED stream:MC_PLAYBACK_STREAM_BUFFERED];
        check([app->song.stringValue isEqual:@"loading Song 123"], "loading lasts until playback starts");
        [app displayTrack:MC_PLAYBACK_PREPARED stream:MC_PLAYBACK_STREAM_BUFFERED];
        check([app->song.stringValue isEqual:@"now playing Song 123"], "prepared tracks are no longer loading");
        [app displayTrack:MC_PLAYBACK_PLAYING stream:MC_PLAYBACK_STREAM_BUFFERING];
        [app updateTransport];
        check([app->song.stringValue isEqual:@"now playing Song 123"], "resuming clears loading");
        for (NSString *name in @[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]) {
            app->window.appearance = [NSAppearance appearanceNamed:name];
            [app->tracks deselectAll:nil];
            check(rowHasColor(app->tracks, 0, @"playing", 0), "playing track uses the theme highlight");
            [app->tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:0] byExtendingSelection:NO];
            check(rowHasColor(app->tracks, 0, @"playing") && rowHasColor(app->tracks, 0, @"playingText", 0),
                  "selected playing track keeps the highlight and gains an outline");
            for (NSTableView *pane in app->panes) {
                check(pane.numberOfRows == 2 && rowHasColor(pane, 1, @"playing"),
                      "playing category uses the theme highlight");
                check(!rowHasColor(pane, 0, @"playing"), "all categories stays unhighlighted");
            }
        }
        app->window.appearance = nil;
        auto *stop = (NSButton *)[bottom viewWithTag:MC_PLAYBACK_STOP];
        check(stop != nil, "transport includes Stop");
        [app displayArtwork:[NSImage imageNamed:NSImageNameFolder]];
        [stop performClick:nil];
        check(stop.state == NSControlStateValueOff, "Stop releases after a click");
        waitFor(app, "stop reaches transport", ^{
            return !app->playButton.state && app->playButton.image == ThemeIcon(@"media-playback-start") &&
                   !app->activeTrack;
        });
        check([app->song.stringValue isEqual:@"nothing playing"] && !bold(app->song, @"nothing playing") &&
                  app->credits.hidden && !app->credits.stringValue.length,
              "stop clears the title and credits even if the queue retains the track");
        check(!app->art.contents, "explicit Stop clears the cover");
        check(!rowHasColor(app->tracks, 0, @"playing"), "stop clears the track highlight");
        for (NSTableView *pane in app->panes) {
            check(!rowHasColor(pane, 1, @"playing"), "stop clears the category highlight");
        }
        check(app->spectrumTimer && ![pixels() isEqual:idle], "stopped analyzer has a visible decay tail");
        waitFor(app, "idle analyzer clears", ^{
            return !app->spectrumTimer && [pixels() isEqual:idle];
        });
        [app->menuBarItem.button performClick:nil];
        MenuBarPlayer *stoppedPanel = app->miniPlayer;
        NSView *status = findControl(stoppedPanel.contentView, @"miniTitle");
        [stoppedPanel layoutIfNeeded];
        check(stoppedPanel.visible && stoppedPanel.meter.hidden && !app->spectrumTimer &&
                  NSHeight(status.superview.bounds) == NSHeight(stoppedPanel.contentView.bounds) &&
                  NSContainsRect(status.superview.bounds, status.frame),
              "opening after Stop sizes the panel and its background to the compact controls");
        [stoppedPanel cancelOperation:nil];
        [app togglePeakMeterColors:nil];
        check(!app->spectrumTimer && ![pixels() isEqual:idle],
              "the colored grid appears while idle without restarting capture");
        for (NSButton *button in @[ app->shuffleButton, app->muteButton ]) {
            [button performClick:nil];
            waitFor(app, "playback mode turns on", ^bool {
                return button.state == NSControlStateValueOn;
            });
            [button performClick:nil];
            waitFor(app, "playback mode turns off", ^bool {
                return button.state == NSControlStateValueOff;
            });
        }
        for (auto mode : {MC_PLAYBACK_REPEAT_LIST, MC_PLAYBACK_REPEAT_TRACK, MC_PLAYBACK_REPEAT_OFF}) {
            [app->repeatButton performClick:nil];
            waitFor(app, "Repeat stays selected for both repeat modes", ^bool {
                auto state = app->playback->State();
                NSString *icon =
                    mode == MC_PLAYBACK_REPEAT_TRACK ? @"media-playlist-repeat-song" : @"media-playlist-repeat";
                return state && state->repeat == mode &&
                       app->repeatButton.state == (mode != MC_PLAYBACK_REPEAT_OFF) &&
                       app->repeatButton.image == ThemeIcon(icon);
            });
        }
        auto trackId = app->rows.list->Id(0);
        app->library->SavePlaylistByIds(*app->core, 0, "Encore", {trackId, trackId},
            [](mc_result r, int64_t, std::string_view) { check(r == MC_OK, "playlist write"); });
        waitFor(app, "sidebar receives playlist", ^{
            return app->playlists.size() == 1;
        });
        auto playlistRow = app->sidebar.numberOfRows - 1;
        /* append a different song so a title sort moves it ahead of both Song 123 occurrences. */
        app->search.stringValue = @"Song 000";
        test.sidebarReloads = 0;
        [app defaultLocalLibrary:nil];
        [app defaultLocalLibrary:nil];
        check(app->sidebar.numberOfRows > playlistRow && [sidebarTitle(app, playlistRow) isEqual:@"Encore"] &&
                  [app playlistIndexAtRow:playlistRow] == -1 && app->playlists.empty(),
              "rapid library switches preserve playlist labels without keeping old drop targets");
        waitFor(app, "latest library supplies the playlist and tracks", ^bool {
            return [app playlistIndexAtRow:playlistRow] >= 0 && app->rows.list && !app->rows.pending;
        });
        check(test.sidebarReloads == 1, "a superseded library cannot repaint the sidebar");
        check(dropRows(app, app->tracks, [NSIndexSet indexSetWithIndex:0], app->sidebar, playlistRow),
              "track drop on playlist");
        waitFor(app, "playlist drop completes", ^{
            return !app->editing;
        });
        [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:playlistRow] byExtendingSelection:NO];
        waitFor(app, "duplicate playlist occurrences preserved", ^{
            return app->tracks.numberOfRows == 3;
        });
        check(app->rows.list->PlaylistTrackId(0) != app->rows.list->PlaylistTrackId(1),
              "distinct entry identity");
        check(app->playback->ClearQueue() == MC_OK, "start with an empty queue");
        check(dropRows(app, app->sidebar, [NSIndexSet indexSetWithIndex:playlistRow], app->sidebar,
                       appkit::queueRow),
              "drag a playlist onto Now Playing");
        waitFor(app, "playlist drop includes duplicates outside the search", ^bool {
            auto current = app->playback->Queue();
            return current && current->Size() == 3 && !app->editing;
        });
        [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow] byExtendingSelection:NO];
        check([trackCell(app, @"Library", 0) isEqual:@"Local"],
              "show the queue's library before metadata arrives");
        app->tracks.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Title" ascending:YES] ];
        waitFor(app, "queue sort", ^bool {
            return !app->rows.sorting && [app->rows sourceRow:0] == 2;
        });
        check(!dropRows(app, app->tracks, [NSIndexSet indexSetWithIndex:0], app->tracks, 3),
              "sorted queue cannot be reordered");
        app->tracks.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Title" ascending:NO] ];
        app->tracks.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Title" ascending:YES] ];
        check(!app->tracks.sortDescriptors.count && [app->rows sourceRow:0] == 0,
              "third click restores queue order");
        [app menuNeedsUpdate:app->sidebar.menu];
        NSMenuItem *oldClear = [app->sidebar.menu itemWithTitle:@"Clear Queue"];
        auto pair = [NSIndexSet indexSetWithIndexesInRange:NSMakeRange(0, 2)];
        check(dropRows(app, app->tracks, pair, app->tracks, 3), "move multiple queue occurrences together");
        waitFor(app, "moving both duplicates to the end preserves the other track", ^bool {
            return [trackCell(app, @"Title", 0) isEqual:@"Song 000"] &&
                   [trackCell(app, @"Title", 2) isEqual:@"Song 123"];
        });
        /* the first displayed row now maps to the second queue entry, an eight-second tone. */
        app->tracks.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Title" ascending:NO] ];
        waitFor(app, "sort the queue with the tone first", ^bool {
            return !app->rows.sorting && [app->rows sourceRow:0] == 1;
        });
        [app->tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:2] byExtendingSelection:NO];
        [app->playButton performClick:nil];
        waitFor(app, "Play after Stop starts at the top of the sorted queue despite another selection", ^bool {
            auto current = app->playback->Queue();
            return current && current->CurrentIndex() == 1 && app->playButton.state;
        });
        [stop performClick:nil];
        waitFor(app, "queue playback stops", ^bool {
            return !app->playButton.state && !app->activeTrack;
        });
        app->tracks.sortDescriptors = @[];
        check(oldClear && [NSApp sendAction:oldClear.action to:oldClear.target from:oldClear] &&
                  app->playback->Queue()->Size() == 3 &&
                  [app->activity.lastObject containsString:@"queue changed"],
              "an older Clear Queue action cannot erase a changed queue");
        clearQueue(app);
        [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:playlistRow] byExtendingSelection:NO];
        waitFor(app, "return to the playlist", ^bool {
            return !app->rows.pending && app->rows.count == 3;
        });
        check([app->tracks tableColumnWithIdentifier:@"Library"].hidden, "only queues show a library column");
        const auto secondOccurrence = app->rows.list->PlaylistTrackId(1);
        app->tracks.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Title" ascending:YES] ];
        waitFor(app, "playlist sort displays the appended song first", ^bool {
            return !app->rows.sorting && [app->rows sourceRow:0] == 2 && [app->rows sourceRow:1] == 0 &&
                   [app->rows sourceRow:2] == 1;
        });
        [app->tracks selectRowIndexes:[NSIndexSet indexSetWithIndex:1] byExtendingSelection:NO];
        [app removeRows:nil];
        waitFor(app, "remove only selected occurrence", ^{
            return app->tracks.numberOfRows == 2 && !app->editing && !app->rows.sorting;
        });
        check(app->rows.list->PlaylistTrackId(0) == secondOccurrence,
              "removing a sorted row preserves the other occurrence");
        [app->sidebar scrollRowToVisible:appkit::searchRow];
        [app->window makeFirstResponder:app->tracks];
        check(!app->search.bezeled && std::abs(searchFill() - 0.5) < 0.01,
              "a saved filter keeps a half-opacity background");
        auto previousPlaylist = app->playlist;
        click(app->search, NSMakePoint(NSMidX(app->search.bounds), NSMidY(app->search.bounds)));
        check(!app->playlist && app->sidebar.selectedRow == appkit::allTracksRow && app->search.bezeled &&
                  app->dockView.showsCategories && app->search.currentEditor && app->search.alphaValue == 1,
              "clicking search leaves a playlist and focuses the library search");
        waitFor(app, "library search reapplies the entered query", ^bool {
            return !app->rows.pending && app->rows.count == 1 && [app->search.stringValue isEqual:@"Song 000"];
        });
        sendKey(app->search.window, @"\e", 0, kVK_Escape);
        check(!app->search.currentEditor && app->window.firstResponder == app->sidebar &&
                  !app->search.stringValue.length && !app->search.bezeled,
              "one Escape releases the field editor after clicking search");
        check(app->playlist == previousPlaylist && app->sidebar.selectedRow == playlistRow,
              "Escape restores the playlist selected before search");
        [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:appkit::queueRow] byExtendingSelection:NO];
        check(app->showingQueue && !app->dockView.showsCategories, "queue selected before Find");
        [app find:nil];
        check(!app->showingQueue && app->sidebar.selectedRow == appkit::allTracksRow &&
                  app->dockView.showsCategories && app->search.currentEditor && app->search.alphaValue == 1,
              "Find leaves Now Playing and focuses the library search");
        [app->search.currentEditor insertText:@"query"];
        sendKey(app->search.window, @"\e", 0, kVK_Escape);
        check(app->showingQueue && app->sidebar.selectedRow == appkit::queueRow && !app->search.currentEditor &&
                  app->window.firstResponder == app->sidebar,
              "Escape restores Now Playing after Find");
        [app find:nil];
        [app->window makeFirstResponder:app->sidebar];
        [app find:nil];
        sendKey(app->search.window, @"\e", 0, kVK_Escape);
        check(!app->search.currentEditor && app->sidebar.selectedRow == appkit::allTracksRow &&
                  app->window.firstResponder == app->sidebar,
              "leaving an empty search discards its old selection");
        click(app->search, NSMakePoint(NSMidX(app->search.bounds), NSMidY(app->search.bounds)));
        check(app->search.currentEditor && app->search.bezeled && !app.showsSearchPrompt,
              "clicking the plain row replaces its prompt with the search field");
        [app->search.currentEditor insertText:@"Song 000"];
        sendKey(app->search.window, @"\r", 0, kVK_Return);
        check(!app->search.currentEditor && app->window.firstResponder == app->sidebar &&
                  [app->search.stringValue isEqual:@"Song 000"],
              "Return leaves search without clearing the query");
        check(!app->search.bezeled && std::abs(searchFill() - 0.5) < 0.01,
              "Return keeps a half-opacity pill behind the accepted query");
        [app find:nil];
        sendKey(app->search.window, @"\x03", NSEventModifierFlagNumericPad, kVK_ANSI_KeypadEnter);
        check(!app->search.currentEditor && app->window.firstResponder == app->sidebar &&
                  [app->search.stringValue isEqual:@"Song 000"],
              "keypad Enter also leaves search without clearing the query");
        [app find:nil];
        [app->window makeFirstResponder:app->sidebar];
        check(!app->search.currentEditor && !app->search.bezeled && std::abs(searchFill() - 0.5) < 0.01,
              "moving focus away keeps the accepted search pill");
        waitFor(app, "ordinary focus changes keep the search active", ^bool {
            return !app->rows.pending && app->rows.count == 1 &&
                   [trackCell(app, @"Title", 0) isEqual:@"Song 000"];
        });
        auto owner = app->sources.front().id;
        mc_playlist_create_options options = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
        options.name = "Source test";
        options.ownership = MC_PLAYLIST_SOURCE;
        options.source_id = owner;
        app->library->CreatePlaylist(*app->core, options, {},
                                     [](mc_result r, int64_t, const mc_error *, void *) {
                                         check(r == MC_OK, "source playlist created");
                                     });
        auto selectSource = ^(NSInteger i) {
            for (size_t row = 0; row < app->sourcePaneRows.size(); ++row) {
                auto entry = app->sourcePaneRows[row];
                if ((!i && entry.kind == SourcePaneRow::AllTracks) ||
                    (i && entry.kind == SourcePaneRow::Source && entry.index == size_t(i - 1))) {
                    [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
                    return;
                }
            }
            check(false, "source row present");
        };
        auto visible = ^(NSString *name) {
            for (NSInteger i = 0; i < app->sidebar.numberOfRows; ++i) {
                if ([[app tableView:app->sidebar
                        objectValueForTableColumn:app->sidebar.tableColumns.firstObject
                                              row:i] isEqual:name]) {
                    return true;
                }
            }
            return false;
        };
        waitFor(app, "all tracks receives source metadata before the first click", ^bool {
            return playlistInSection(app, @"Source test", false);
        });
        auto clickSource = [&](size_t index) {
            NSInteger row = 0;
            for (const auto &item : app->sourcePaneRows) {
                if (item.kind == SourcePaneRow::Source && item.index == index) {
                    [app->sidebar scrollRowToVisible:row];
                    NSRect rect = [app->sidebar rectOfRow:row];
                    click(app->sidebar, NSMakePoint(NSMidX(rect), NSMidY(rect)));
                    return;
                }
                ++row;
            }
            check(false, "source available to click");
        };
        auto sourceTable = app->sidebar;
        auto sourceRow = [&](int32_t identity) -> NSInteger {
            for (size_t i = 0; i < app->sourcePaneRows.size(); ++i) {
                const auto &item = app->sourcePaneRows[i];
                if (item.kind == SourcePaneRow::Source && item.id == identity) {
                    return i;
                }
            }
            return -1;
        };
        NSInteger firstRow = sourceRow(owner);
        check(firstRow >= 0 && app->sourcePaneRows[firstRow].childCount == 1 &&
                  !app->sourcePaneRows[firstRow].expanded,
              "eager metadata supplies a collapsed branch");
        if (AppKitSupportsGlass()) {
            [app toggleLiquidGlass:nil];
            check(std::abs(searchFill() - 0.5) < 0.01, "glass preserves the accepted search pill");
            sidebarTestTime = 1;
            auto frameAt = [&](double elapsed) {
                sidebarTestTime = 1 + elapsed;
                [sourceTable advanceFrame];
            };
            auto alpha = [&](NSInteger row, NSInteger x, NSInteger y = -1) {
                NSRect rect = [sourceTable rectOfRow:row];
                NSBitmapImageRep *bitmap = render(sourceTable, rect, ^{
                    [sourceTable drawRow:row clipRect:rect];
                });
                return [bitmap colorAtX:x y:y < 0 ? bitmap.pixelsHigh / 2 : y].alphaComponent;
            };
            [sourceTable scrollRowToVisible:firstRow];
            NSRect first = [sourceTable rectOfRow:firstRow];
            auto point = NSMakePoint(NSMidX(first), NSMidY(first));
            auto add = [sourceTable addButtonForSource:owner];
            [sourceTable mouseMoved:mouseEvent(sourceTable, NSEventTypeMouseMoved, point)];
            frameAt(.055);
            check(std::abs(add.alphaValue - .5) < .01 && std::abs(alpha(firstRow, 8) - .02) < .008,
                  "the row and its add button fade in together");
            frameAt(.11);
            CGFloat selectedAlpha = alpha(appkit::allTracksRow, 8);
            check(add.alphaValue == 1 && std::abs(alpha(firstRow, 8) - .04) < .008 &&
                      (std::abs(selectedAlpha - .90) < .01 || std::abs(selectedAlpha - .30) < .01),
                  "glass hover and selection use their theme opacities");
            check(std::abs(alpha(firstRow, 36, 1) - .04) < .008 && alpha(firstRow, 6, 4) < .015 &&
                      std::abs(alpha(appkit::allTracksRow, 36, 1) - selectedAlpha) < .01,
                  "glass hover reaches the selection's top edge and follows its rounded corner");
            [sourceTable mouseDown:mouseEvent(sourceTable, NSEventTypeLeftMouseDown, point)];
            frameAt(.11 + .0675);
            NSRect child = [sourceTable rectOfRow:firstRow + 1];
            check(NSHeight(child) == 13 && NSMinY([sourceTable rectOfRow:firstRow + 2]) == NSMaxY(child),
                  "selecting a different source reveals half a row and moves the following rows");
            [sourceTable mouseDown:mouseEvent(sourceTable, NSEventTypeLeftMouseDown, point)];
            check(NSHeight([sourceTable rectOfRow:firstRow + 1]) == 13, "reversing preserves the visible clip");
            frameAt(.22);
            check(std::abs(alpha(appkit::allTracksRow, 8) - selectedAlpha / 2) < .02 &&
                      std::abs(alpha(firstRow, 8) - selectedAlpha / 2) < .03,
                  "selection crossfades in place even while reversing a branch");
            frameAt(.34);
            check(!visible(@"Source test") && std::abs(alpha(firstRow, 8) - selectedAlpha) < .01,
                  "the final hovered selection retains its full opacity");
            [sourceTable mouseExited:mouseEvent(sourceTable, NSEventTypeMouseMoved, point)];
            frameAt(.46);
            check(add.alphaValue == 0 && !sourceTable.globalPlaylistAdd.hidden,
                  "the source action fades out while global creation remains available");
            sidebarTestTime.reset();
            [app toggleLiquidGlass:nil];
        }
        clickSource(0);
        waitFor(app, "owner shows its playlist and global playlist", ^{
            return app->source == owner && !app->rows.pending && playlistInSection(app, @"Source test", true) &&
                   playlistInSection(app, @"Encore", false);
        });
        auto version = app->rows.generation;
        NSRect selectedSource = [app->sidebar rectOfRow:firstRow];
        NSPoint arrow = NSMakePoint(NSMaxX(selectedSource) - 13, NSMidY(selectedSource));
        click(app->sidebar, arrow);
        waitFor(app, "the closing branch retires its child rows", ^bool {
            return !visible(@"Source test");
        });
        check(app->source == owner && app->rows.generation == version &&
                  [app->search.stringValue isEqual:@"Song 000"],
              "a second click collapses the branch without replacing the filtered result");
        clickSource(0);
        check(playlistInSection(app, @"Source test", true) && app->rows.generation == version,
              "a repeated click reopens only the branch");
        if (AppKitSupportsGlass()) {
            auto checkAddButtons = [&](CGFloat inset) {
                NSRect row = [app->sidebar rectOfRow:app->sidebar.selectedRow];
                NSRect add = [app->sidebar addButtonForSource:owner].frame;
                check(![app->sidebar addButtonForSource:owner].hidden &&
                          !app->sidebar.globalPlaylistAdd.hidden && NSMidY(add) == NSMidY(row) &&
                          NSMidX(add) + 22 == NSMidX(app->sidebar.globalPlaylistAdd.frame),
                      "the source add button is immediately before the persistent chevron");
                check(NSMaxX(row) - NSMaxX(add) == inset + 22,
                      "the add button clears the selection's right edge");
            };
            checkAddButtons(2);
            [app toggleLiquidGlass:nil];
            checkAddButtons(7);
            [app reloadSidebar];
            checkAddButtons(7);
            [app toggleLiquidGlass:nil];
            checkAddButtons(2);
        }
        [app find:nil];
        check(app->source == owner && app->search.currentEditor, "Find respects a searchable source");
        sendKey(app->search.window, @"\e", 0, kVK_Escape);
        check(!app->search.currentEditor && !app->search.stringValue.length && !app->search.bezeled &&
                  app->window.firstResponder == app->sidebar,
              "Escape clears search and returns focus to the sidebar");
        check(app.showsSearchPrompt && searchFill() == 0, "clearing the search restores the plain row");
        waitFor(app, "Escape restores the selected source's tracks", ^bool {
            return app->source == owner && !app->rows.pending && app->rows.count > 1;
        });

        [app find:nil];
        check(app->search.currentEditor, "Find reopens the empty search");
        [app->search.currentEditor insertText:@"pending"];
        sendKey(app->search.window, @"\e", 0, kVK_Escape);
        check(!app->search.currentEditor && !app->search.stringValue.length && app->source == owner,
              "Escape also dismisses a pending search before it filters the tracks");
        selectSource(2);
        waitFor(app, "other source leaves the first branch open", ^{
            return app->source != owner && playlistInSection(app, @"Source test", true) && visible(@"Encore");
        });
        selectSource(0);
        waitFor(app, "all tracks lists both source and global playlists under Playlists", ^bool {
            return !app->source && playlistInSection(app, @"Source test", false) &&
                   playlistInSection(app, @"Encore", false);
        });
        [app newPlaylist:[app creationMenu:app->sidebar.globalPlaylistAdd].itemArray.firstObject];
        auto inlineEditor = [&]() -> NSTextView * {
            id responder = app->sidebar.window.firstResponder;
            return [responder isKindOfClass:NSTextView.class] && [responder isFieldEditor] &&
                           [responder delegate] != app->search
                       ? responder
                       : nil;
        };
        check(inlineEditor() && !app->window.attachedSheet, "plus edits new playlist inline");
        auto globalEditorLeft = NSMinX([(NSTextField *)inlineEditor().delegate frame]);
        [inlineEditor() setString:@"Inline playlist"];
        [inlineEditor() doCommandBySelector:@selector(insertNewline:)];
        waitFor(app, "Return creates playlist", ^{
            return visible(@"Inline playlist");
        });
        [app newPlaylist:[app creationMenu:app->sidebar.globalPlaylistAdd].itemArray.firstObject];
        [inlineEditor() setString:@"Cancelled"];
        [inlineEditor() doCommandBySelector:@selector(cancelOperation:)];
        check(!inlineEditor() && !visible(@"Cancelled"), "Escape discards draft");
        NSInteger renameRow = -1;
        for (NSInteger row = 0; row < app->sidebar.numberOfRows; ++row) {
            if ([[app tableView:app->sidebar
                    objectValueForTableColumn:app->sidebar.tableColumns.firstObject
                                          row:row] isEqual:@"Inline playlist"]) {
                renameRow = row;
            }
        }
        check(renameRow >= 0, "new playlist in sidebar");
        [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:renameRow] byExtendingSelection:NO];
        NSMenuItem *rename =
            [[NSApp.mainMenu itemWithTitle:@"Library"].submenu itemWithTitle:@"Rename Playlist…"];
        [NSApp sendAction:rename.action to:rename.target from:rename];
        check([inlineEditor().string isEqual:@"Inline playlist"], "rename starts with existing title");
        [inlineEditor() setString:@"Renamed inline"];
        [inlineEditor() doCommandBySelector:@selector(insertNewline:)];
        waitFor(app, "Return renames existing playlist", ^{
            return visible(@"Renamed inline") && !visible(@"Inline playlist");
        });
        NSMenuItem *removePlaylist =
            [[NSApp.mainMenu itemWithTitle:@"Library"].submenu itemWithTitle:@"Delete Playlist…"];
        [NSApp sendAction:removePlaylist.action to:removePlaylist.target from:removePlaylist];
        check(app->window.attachedSheet && visible(@"Renamed inline"), "deleting a playlist asks first");
        [app->window endSheet:app->window.attachedSheet returnCode:NSAlertFirstButtonReturn];
        waitFor(app, "confirmed deletion removes only the selected playlist", ^bool {
            return !app->window.attachedSheet && !visible(@"Renamed inline") && visible(@"Encore");
        });
        selectSource(2);
        auto secondOwner = *app->source;
        auto secondAdd = [app->sidebar addButtonForSource:secondOwner];
        check(NSMidX(secondAdd.frame) == NSMidX(sourceTable.globalPlaylistAdd.frame),
              "the empty source uses the last button column");
        [app newPlaylist:[app creationMenu:[app->sidebar addButtonForSource:owner]].itemArray.firstObject];
        check(app->source == secondOwner && app->playlistEditor.source == owner,
              "the unselected source owns its draft without replacing the active source");
        check(NSMinX([(NSTextField *)inlineEditor().delegate frame]) == globalEditorLeft + 12,
              "the nested editor follows the icon and label indent");
        [inlineEditor() setString:@"  "];
        [inlineEditor() doCommandBySelector:@selector(insertNewline:)];
        check(inlineEditor() && !app->editing, "blank name keeps draft open");
        [inlineEditor() setString:@"Clicked away"];
        [app->window makeFirstResponder:app->tracks];
        check(!inlineEditor() && !app->editing && !visible(@"Clicked away"), "leaving field discards draft");
        [app newPlaylist:[app creationMenu:[app->sidebar addButtonForSource:owner]].itemArray.firstObject];
        [inlineEditor() setString:@"Inline source playlist"];
        [inlineEditor() doCommandBySelector:@selector(insertNewline:)];
        waitFor(app, "source plus creates owned playlist", ^{
            return visible(@"Inline source playlist");
        });
        check(app->source == secondOwner && playlistInSection(app, @"Inline source playlist", true),
              "the scoped reply retains an edit under another source");
        selectSource(0);
        check(playlistInSection(app, @"Inline source playlist", false) &&
                  playlistInSection(app, @"Inline source playlist", true),
              "new source playlist appears in the combined list");
        [app newPlaylist:[app creationMenu:secondAdd].itemArray.firstObject];
        [inlineEditor() setString:@"Second branch"];
        [inlineEditor() doCommandBySelector:@selector(insertNewline:)];
        waitFor(app, "creating a first child expands its branch alongside an existing branch", ^bool {
            return !app->editing && !app->source && playlistInSection(app, @"Second branch", true) &&
                   playlistInSection(app, @"Inline source playlist", true);
        });
        auto chooseCopy = [&](NSString *name, bool nested) {
            for (size_t i = 0; i < app->sourcePaneRows.size(); ++i) {
                const auto &item = app->sourcePaneRows[i];
                if (item.kind == SourcePaneRow::Playlist && item.indented == nested &&
                    [item.title isEqual:name]) {
                    [sourceTable selectRowIndexes:[NSIndexSet indexSetWithIndex:i] byExtendingSelection:NO];
                    return;
                }
            }
            check(false, "playlist copy is present");
        };
        chooseCopy(@"Inline source playlist", true);
        auto nestedID = app->playlist;
        [app menuNeedsUpdate:sourceTable.menu];
        NSMenuItem *renameChild = [sourceTable.menu itemWithTitle:@"Rename Playlist…"];
        check(renameChild && renameChild.tag == nestedID, "context menu records the clicked playlist ID");
        [app reloadSidebar];
        [app renamePlaylist:renameChild];
        check(app->playlistEditor.source == owner && [inlineEditor().string isEqual:@"Inline source playlist"],
              "the nested menu edits the clicked copy");
        [inlineEditor() setString:@"Zebra"];
        [inlineEditor() doCommandBySelector:@selector(insertNewline:)];
        waitFor(app, "a reorder preserves nested selection and updates both copies", ^bool {
            return !app->editing && app->playlist == nestedID && playlistInSection(app, @"Zebra", false) &&
                   [sidebarTitle(app, sourceTable.selectedRow) isEqual:@"Zebra"] &&
                   app->sourcePaneRows.at(sourceTable.selectedRow).indented;
        });
        chooseCopy(@"Zebra", false);
        [app reloadSidebar];
        check(!app->sourcePaneRows.at(sourceTable.selectedRow).indented &&
                  [sidebarTitle(app, sourceTable.selectedRow) isEqual:@"Zebra"],
              "refresh keeps selection on the combined copy");
        [app deletePlaylist:nil];
        [app->window endSheet:app->window.attachedSheet returnCode:NSAlertFirstButtonReturn];
        waitFor(app, "deletion retires both copies without closing the other branch", ^bool {
            return !app->editing && !app->playlist && !visible(@"Zebra") &&
                   playlistInSection(app, @"Second branch", true);
        });
        selectSource(2);
        check(playlistInSection(app, @"Source test", true), "source draft retains ownership");
        selectSource(0);
        checkSmartPlaylists(app, interactive);
        [app dockSourcesOnRight:YES];
        check(app->dockView.sourcesRight, "sidebar dock");
        NSRect albumPane = app->panes[2].enclosingScrollView.frame;
        dragPane(app, app->panes[0].headerView, NSMakePoint(NSMidX(albumPane), NSMaxY(albumPane) - 8));
        [app dockPlaybackAtTop:NO];
        check(app->root.arrangedSubviews.lastObject == app->transport, "playback dock");
        /* projectM opens a separate application that can take focus. */
        if (interactive) {
            [app->visualizerButton performClick:nil];
            check(app->visualizerButton.state, "transport visualizer button shows active");
            check(api::HideVisualizer(*app->core) == MC_OK, "visualizer closes independently of AppKit");
            waitFor(app, "transport visualizer button clears after external close", ^{
                return !app->visualizerButton.state;
            });
        }
        const auto windowNumber = app->window.windowNumber;
        auto onScreen = [windowNumber] {
            NSArray *windows =
                CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
            for (NSDictionary *info in windows) {
                if ([info[(__bridge NSString *)kCGWindowNumber] integerValue] == windowNumber) {
                    return true;
                }
            }
            return false;
        };
        [app showAppearance:nil];
        [findControl(app->settingsPanel.contentView, @"flipTransportControls") performClick:nil];
        [app->settingsPanel close];
        check(app->window.visible && (!interactive || onScreen()), "the library window is open before quit");
        [app showRemoteLibraries:nil];
        NSTableView *servers =
            (NSTableView *)findControl(app->window.attachedSheet.contentView, @"connections");
        check(![(NSButton *)[servers viewAtColumn:0 row:0 makeIfNecessary:YES] state] &&
                  ![(NSButton *)[servers viewAtColumn:0 row:1 makeIfNecessary:YES] state],
              "closed and unchecked connections stay saved without reopening");
        [[servers viewAtColumn:0 row:0 makeIfNecessary:YES] performClick:nil];
        [[servers viewAtColumn:0 row:1 makeIfNecessary:YES] performClick:nil];
        [findControl(app->window.attachedSheet.contentView, @"apply") performClick:nil];
        waitFor(app, "connect before shutdown", ^bool {
            return app->activeRemote && !app->pendingRemote;
        });
        libraryTabs(app).selectedSegment = 1;
        [app chooseLibrary:libraryTabs(app)];
        waitFor(app, "save Office as the active server", ^bool {
            return !app->pendingRemote && libraryTabs(app).selectedSegment == 1;
        });
        [app defaultLocalLibrary:nil];
        waitFor(app, "local playlists and albums are ready after leaving Office", ^bool {
            return visible(@"Encore") && !app->playlists.empty() && !app->rows.pending &&
                   app->panes[2].numberOfRows > 1 && app->categoryStates[2].pages.count(0);
        });
        check(!app->playbackRemote && app->playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
              "browsing Local releases Office immediately");
        check(dropRows(app, app->panes[2], [NSIndexSet indexSetWithIndex:1], app->sidebar, appkit::queueRow),
              "Local can queue categories immediately after leaving Office");
        for (NSInteger row = 0; row < app->sidebar.numberOfRows; ++row) {
            if ([sidebarTitle(app, row) isEqual:@"Encore"]) {
                [app->sidebar selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
                break;
            }
        }
        waitFor(app, "reload the local playlist", ^bool {
            return app->tracks.numberOfRows == 2 && !app->rows.pending;
        });
        check(!app->playbackRemote && app->playback->Status().destination == MC_PLAYBACK_DESTINATION_LOCAL,
              "browsing a local playlist keeps the local destination");
        [app playSelection:nil];
        waitFor(app, "play the local selection locally", ^bool {
            auto state = app->playback->State();
            return state && state->stream == MC_PLAYBACK_STREAM_PLAYING;
        });

        /* switch before the dispatcher can deliver the sort page. */
        app->tracks.sortDescriptors = @[ [NSSortDescriptor sortDescriptorWithKey:@"Title" ascending:NO] ];
        check(app->rows.sorting, "sorting a playlist submits a page read");
        libraryTabs(app).selectedSegment = 1;
        [app chooseLibrary:libraryTabs(app)];
        check(!app->rows.sorting, "switching libraries retires the old sort immediately");
        waitFor(app, "the remote library replaces the sorting playlist", ^bool {
            return
                [app browsingRemote] && app->rows.list && !app->rows.pending && app->tracks.numberOfRows == 0;
        });
        check(app->playbackRemote == app->activeRemote &&
                  app->playback->Status().destination == MC_PLAYBACK_DESTINATION_REMOTE,
              "returning to Office restores its playback destination");
        RemoteTab *office = app->activeRemote;
        [app dockTabsAtBottom:YES];
        dragLibraryTab(app, 0, 2);
        check([[libraryTabs(app) labelForSegment:2] isEqual:@"Local"] &&
                  libraryTabs(app).selectedSegment == 0 && app->activeRemote == office &&
                  app->playbackRemote == office,
              "moving Local past both servers keeps Office selected");
        dragLibraryTab(app, 0, 1);
        check([[libraryTabs(app) labelForSegment:1] isEqual:@"Office"] &&
                  libraryTabs(app).selectedSegment == 1 && app->activeRemote == office,
              "dragging the active server moves its selection");
        [app
            applicationWillTerminate:[NSNotification notificationWithName:NSApplicationWillTerminateNotification
                                                                   object:application]];
        check(!app->remoteTabs.count && !app->activeRemote && !app->playbackRemote,
              "quit releases remote tabs");
        check(!app->window.visible && !onScreen(), "quit removes the library window from the screen");
        puts("AppKit native library checks passed");
    }
    return 0;
}
@end

int main(int argc, const char **argv) {
    @autoreleasepool {
        if ((argc == 3 || argc == 4) && std::string_view(argv[1]) == "--serve") {
            mc_context_options options = MC_CONTEXT_OPTIONS_DEFAULT;
            options.plugin_directory = argv[2];

            api::Context context(options);
            if (argc == 4) {
                auto local = context.GetDefaultLocalLibrary();
                bool scanned = false;
                auto listener = local.RegisterIndexerListener(context, [&](const mc_indexer_event &event) {
                    if (event.type == MC_INDEXER_FINISHED) {
                        scanned = true;
                    }
                });
                check(local.SetIndexerPaths(context, { argv[3] }) == MC_OK,
                      "scan the remote fixture");
                auto library = context.GetLibrary();
                check(library.has_value(), "remote test library available");
                int pending = scrollPlaylistCount;
                for (int i = 0; i < scrollPlaylistCount; ++i) {
                    std::string name = "Playlist " + std::to_string(i);
                    mc_playlist_create_options playlist = MC_PLAYLIST_CREATE_OPTIONS_DEFAULT;
                    playlist.name = name.c_str();
                    if (i == 2 || i == 10) {
                        playlist.ownership = MC_PLAYLIST_SOURCE;
                        playlist.source_id = 0;
                    }
                    library->CreatePlaylist(
                        context, playlist, {},
                        [](mc_result result, int64_t, const mc_error *, void *data) {
                            check(result == MC_OK, "create remote playlist");
                            --*static_cast<int *>(data);
                        },
                        &pending);
                }
                while (!scanned || pending) {
                    check(context.WaitAndDispatch() == MC_OK, "prepare the remote library");
                }
            }
            bool done = false;
            std::thread input([&] {
                getchar();
                check(context.PostAsync([&] { done = true; }) == MC_OK, "stop test server");
            });
            puts("ready");
            fflush(stdout);
            while (!done) {
                check(context.WaitAndDispatch() == MC_OK, "dispatch test server");
            }
            input.join();
            return 0;
        }
        check(argc == 2, "fixture directory required");
        return [Browser checkApplication:argv[1]];
    }
}
