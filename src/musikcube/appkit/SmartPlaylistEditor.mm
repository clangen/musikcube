#import "Browser.h"
#import "SmartRuleTable.h"

namespace {
constexpr NSTimeInterval countDelay = 0.3;
constexpr NSInteger allSourcesTag = -1;
constexpr CGFloat sheetWidth = 760;
constexpr CGFloat sheetHeight = 412;
constexpr CGFloat sheetMargin = 16;
constexpr CGFloat formTop = 16;
constexpr CGFloat rowStep = 31;
constexpr CGFloat nameY = sheetHeight - formTop - appkit::ruleFieldHeight;
constexpr CGFloat orderY = nameY - rowStep;
constexpr CGFloat labelX = 12;
constexpr CGFloat labelWidth = 62;
constexpr CGFloat labelGap = 8;
constexpr CGFloat labelHeight = 18;
constexpr CGFloat labelOffset = 1;
constexpr CGFloat nameX = labelX + labelWidth + labelGap;
constexpr CGFloat nameWidth = 310;
constexpr CGFloat ownerLabelX = nameX + nameWidth + labelX;
constexpr CGFloat ownerX = ownerLabelX + labelWidth + labelGap;
constexpr CGFloat popupInset = 3;
constexpr CGFloat popupHeight = 23;
constexpr CGFloat popupOffset = (popupHeight - appkit::ruleFieldHeight) / 2;
constexpr CGFloat limitX = ownerX + 82;
constexpr CGFloat limitWidth = 90;
constexpr CGFloat unitGap = 5, unitWidth = 48;
constexpr CGFloat rulesBottom = 54;
constexpr CGFloat rulesTopGap = 12;
constexpr CGFloat buttonWidth = 90;
constexpr CGFloat buttonHeight = 26;
constexpr CGFloat buttonY = 12;
constexpr CGFloat buttonStep = buttonWidth + 7;
constexpr CGFloat saveX = sheetWidth - sheetMargin - buttonWidth + 2;
constexpr CGFloat refreshX = saveX - 2 * buttonStep;
constexpr CGFloat messageX = sheetMargin + 2;
constexpr CGFloat messageWidth = refreshX - labelGap - messageX;
constexpr CGFloat messageMaxHeight = 2 * labelHeight;

enum class Phase { Loading, Ready, Saving, Retry, Reload, Unknown, Closed };

NSString *validationMessage(std::wstring_view key) {
    if (key == L"smart_group_empty") {
        return @"Add a rule to the empty group or remove it.";
    }
    if (key == L"smart_limit_error") {
        return @"Enter a track limit from 1 to 2,147,483,647.";
    }
    if (key == L"smart_enter_value") {
        return @"Enter a value for the highlighted rule.";
    }
    if (key == L"smart_bad_number") {
        return @"Enter a whole number in the allowed range.";
    }
    return @"This library cannot edit the saved rules or order. The original is unchanged.";
}

NSString *orderName(mc_track_search_order order) {
    static NSString *const names[] = {@"Album",
                                      @"Title",
                                      @"Artist",
                                      @"Earliest added",
                                      @"Recently added",
                                      @"Least recently updated",
                                      @"Recently updated",
                                      @"Least recently played",
                                      @"Recently played",
                                      @"Lowest rated",
                                      @"Highest rated",
                                      @"Least played",
                                      @"Most played",
                                      @"Genre",
                                      @"Duration"};
    return size_t(order) < std::size(names) ? names[order]
                                            : [NSString stringWithFormat:@"Order %u", unsigned(order)];
}
} // namespace

@interface SmartPlaylistEditor () <NSTextFieldDelegate>
- (BOOL)accept:(uint64_t)version;
- (void)failed:(mc_result)status message:(NSString *)message;
@end

namespace {
/* an accepted request can still complete after cancellation or sheet teardown. */
template <class F> auto completion(SmartPlaylistEditor *editor, uint64_t version, F done) {
    __weak SmartPlaylistEditor *weak = editor;
    return [weak, version, done](mc_result status, auto value, std::string_view diagnostic) {
        SmartPlaylistEditor *sheet = weak;
        if (![sheet accept:version]) {
            return;
        }
        if (status != MC_OK) {
            [sheet failed:status message:Text(diagnostic)];
            return;
        }
        try {
            done(sheet, std::move(value));
        } catch (const api::Error &error) {
            [sheet failed:error.Result() message:Text(error.what())];
        }
    };
}
} // namespace

@implementation SmartPlaylistEditor {
    __weak Browser *browser;
    /* the browser invalidates its sheet before replacing either borrowed handle. */
    api::Context *core;
    const api::Library *library;
    uint64_t libraryVersion, generation, revision;
    mc_request_id pending;
    int64_t identity;
    std::optional<int32_t> source;
    std::optional<api::TrackPredicateQuery> incoming;
    api::TrackPredicateQuerySchema schema;
    smart::Draft draft;
    Phase phase;
    NSTimer *timer;
    SmartRuleTable *rules;
    NSTextField *name, *limit, *message;
    NSPopUpButton *owners, *orders;
    NSButton *limited, *refresh, *save, *cancel;
}

- (instancetype)initWithBrowser:(Browser *)host
                        context:(api::Context &)context
                        library:(const api::Library &)active
                     generation:(uint64_t)token
                        sources:(const std::vector<api::SourceEntry> &)sources
                     playlistID:(int64_t)playlistID
                         source:(std::optional<int32_t>)owner {
    NSWindow *panel = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, sheetWidth, sheetHeight)
                                                  styleMask:NSWindowStyleMaskTitled
                                                    backing:NSBackingStoreBuffered
                                                      defer:NO];
    if ((self = [super initWithWindow:panel])) {
        browser = host;
        libraryVersion = token;
        core = &context;
        library = &active;
        identity = playlistID;
        source = owner;
        panel.title = identity ? @"Edit Smart Playlist" : @"New Smart Playlist";
        panel.autorecalculatesKeyViewLoop = YES;
        NSView *body = panel.contentView;
        auto place = [&](NSControl *control, NSString *key, NSString *label, NSRect frame,
                         SEL action = nullptr) {
            control.controlSize = NSControlSizeSmall;
            control.font = [NSFont systemFontOfSize:appkit::bodyFontSize];
            control.frame = frame;
            control.identifier = key;
            control.accessibilityLabel = label;
            if (action) {
                control.target = self;
                control.action = action;
            }
            [body addSubview:control];
        };
        auto label = [&](NSString *title, CGFloat x, CGFloat y, CGFloat width) {
            NSTextField *text = SettingsLabel(title);
            text.font = [NSFont systemFontOfSize:appkit::bodyFontSize];
            text.frame = NSMakeRect(x, y + labelOffset, width, labelHeight);
            [body addSubview:text];
        };
        label(@"Name", labelX, nameY, labelWidth);
        name = [NSTextField textFieldWithString:@""];
        name.placeholderString = @"Playlist name";
        name.delegate = self;
        place(name, @"smartName", @"Playlist name",
              NSMakeRect(nameX, nameY, nameWidth, appkit::ruleFieldHeight));
        label(@"Owner", ownerLabelX, nameY, labelWidth);
        owners = [NSPopUpButton new];
        [owners addItemWithTitle:@"All sources"];
        owners.lastItem.tag = allSourcesTag;
        for (const auto &entry : sources) {
            NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:Text(entry.label)
                                                          action:nil
                                                   keyEquivalent:@""];
            item.tag = entry.id;
            [owners.menu addItem:item];
        }
        place(owners, @"smartOwner", @"Playlist owner",
              NSMakeRect(ownerX, nameY - popupOffset, sheetWidth - sheetMargin - ownerX, popupHeight),
              @selector(changeOwner:));
        label(@"Order by", labelX, orderY, labelWidth);
        orders = [NSPopUpButton new];
        place(orders, @"smartOrder", @"Order by",
              NSMakeRect(nameX - popupInset, orderY - popupOffset, nameWidth + 2 * popupInset, popupHeight),
              @selector(changed:));
        limited = [NSButton checkboxWithTitle:@"Limit to" target:self action:@selector(changed:)];
        place(limited, @"smartLimited", @"Limit tracks",
              NSMakeRect(ownerX, orderY, limitX - ownerX - unitGap, appkit::ruleFieldHeight));
        limit = [NSTextField textFieldWithString:Text(draft.limit)];
        limit.delegate = self;
        place(limit, @"smartLimit", @"Maximum tracks",
              NSMakeRect(limitX, orderY, limitWidth, appkit::ruleFieldHeight));
        label(@"tracks", limitX + limitWidth + unitGap, orderY, unitWidth);

        __weak SmartPlaylistEditor *weak = self;
        rules = [[SmartRuleTable alloc]
            initWithFrame:NSMakeRect(sheetMargin, rulesBottom, sheetWidth - 2 * sheetMargin,
                                     orderY - rulesTopGap - rulesBottom)
                    draft:draft
                   schema:schema
                  changed:^{
                      [weak changed:nil];
                  }];
        [body addSubview:rules];
        message = [NSTextField wrappingLabelWithString:@""];
        message.maximumNumberOfLines = 2;
        place(message, @"smartMessage", @"Matching tracks", NSZeroRect);
        auto button = [&](NSString *title, NSString *key, CGFloat x, SEL action) {
            auto view = [NSButton buttonWithTitle:title target:self action:action];
            place(view, key, title, NSMakeRect(x, buttonY, buttonWidth, buttonHeight));
            return view;
        };
        refresh = button(@"Refresh", @"smartRefresh", refreshX, @selector(refresh:));
        cancel = button(@"Cancel", @"smartCancel", saveX - buttonStep, @selector(cancelOperation:));
        cancel.keyEquivalent = @"\e";
        save = button(@"Save", @"smartSave", saveX, @selector(save:));
        save.keyEquivalent = @"\r";
        panel.initialFirstResponder = name;
    }
    return self;
}

- (void)beginIn:(NSWindow *)parent {
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(self.window);
#endif
    /* keep the draft alive until AppKit finishes dismissing the reusable rows. */
    [parent beginSheet:self.window
        completionHandler:^(NSModalResponse) {
            [self invalidate];
        }];
    [self loadDefinition];
}

- (BOOL)current {
    return phase != Phase::Closed && [browser isCurrentLibrary:libraryVersion];
}
- (void)cancelPending {
    ++generation;
    [timer invalidate];
    timer = nil;
    if (pending) {
        core->Cancel(std::exchange(pending, 0));
    }
}
- (BOOL)accept:(uint64_t)version {
    if (version != generation || ![self current]) {
        return NO;
    }
    pending = 0;
    return YES;
}
- (void)invalidate {
    if (phase != Phase::Closed) {
        [self setPhase:Phase::Closed];
        [self cancelPending];
        [self.window.sheetParent endSheet:self.window];
        [browser endSmartEditor:self];
    }
}
- (void)cancelOperation:(id)sender {
    if (phase != Phase::Saving) {
        [self invalidate];
    }
}
- (void)setPhase:(Phase)next {
    phase = next;
    BOOL ready = next == Phase::Ready;
    rules.editable = orders.enabled = limited.enabled = name.enabled = owners.enabled = ready;
    limit.enabled = ready && draft.limited;
    cancel.enabled = next != Phase::Saving;
    save.enabled = NO;
    refresh.enabled = ready || next == Phase::Retry || next == Phase::Reload;
    refresh.title = next == Phase::Reload ? @"Reload" : @"Refresh";
    refresh.accessibilityLabel = refresh.title;
}
- (void)status:(NSString *)text error:(BOOL)error {
    message.stringValue = text;
    const NSSize size = [message.cell cellSizeForBounds:NSMakeRect(0, 0, messageWidth, messageMaxHeight)];
    const CGFloat height = std::min(messageMaxHeight, ceil(size.height));
    message.frame = NSMakeRect(messageX, floor(buttonY + (buttonHeight - height) / 2), messageWidth, height);
    message.toolTip = text;
    message.textColor = error ? NSColor.systemRedColor : NSColor.secondaryLabelColor;
    message.accessibilityLabel = text;
}
- (void)failed:(mc_result)status message:(NSString *)detail {
    if (phase == Phase::Saving && status == MC_ERROR_STALE_SNAPSHOT) {
        [self setPhase:Phase::Reload];
        [self status:@"This playlist changed elsewhere. Reload to discard your draft and read the saved rules."
               error:YES];
        return;
    }
    if (phase == Phase::Saving && status == MC_ERROR_OUTCOME_UNKNOWN) {
        [browser refreshSidebar];
        [self setPhase:identity ? Phase::Reload : Phase::Unknown];
        [self status:identity
                         ? @"Save unconfirmed. Reload the saved playlist before editing again."
                         : @"Save unconfirmed. Close this sheet and check your playlists before trying again."
               error:YES];
        return;
    }
    if (phase == Phase::Loading) {
        [self setPhase:identity && !revision ? Phase::Reload : Phase::Retry];
    } else if (phase == Phase::Saving) {
        [self setPhase:Phase::Ready];
        save.enabled = YES;
    }
    if (status == MC_ERROR_REQUEST_TOO_LARGE) {
        save.enabled = NO;
        detail = @"Shorten the text, remove a rule or reduce nesting.";
    }
    [self status:detail.length ? detail : Text(api::Error(status).what()) error:YES];
}
- (mc_playlist_owner)queryOwner {
    return {source ? MC_PLAYLIST_SOURCE : MC_PLAYLIST_GLOBAL, source.value_or(0)};
}
- (void)loadDefinition {
    if (![self current]) {
        return;
    }
    [self cancelPending];
    if (!identity) {
        [self loadSchema];
        return;
    }
    [self setPhase:Phase::Loading];
    [self status:@"Loading saved rules…" error:NO];
    revision = 0;
    try {
        pending = library->ReadSmartPlaylistDefinition(
            *core, identity,
            completion(self, generation,
                       [](SmartPlaylistEditor *sheet, api::SmartPlaylistDefinition definition) {
                           sheet->revision = definition.revision;
                           sheet->source = definition.entry.sourceId;
                           sheet->name.stringValue = Text(definition.entry.name);
                           sheet->incoming = std::move(definition.query);
                           [sheet loadSchema];
                       }));
    } catch (const api::Error &error) {
        [self failed:error.Result() message:Text(error.what())];
    }
}
- (void)loadSchema {
    if (![self current]) {
        return;
    }
    [self cancelPending];
    [self setPhase:Phase::Loading];
    [self status:@"Loading fields…" error:NO];
    if (![owners selectItemWithTag:source.value_or(allSourcesTag)] && source) {
        [owners addItemWithTitle:[NSString stringWithFormat:@"Source %d", *source]];
        owners.lastItem.tag = *source;
        [owners selectItemWithTag:*source];
    }
    auto owner = [self queryOwner];
    try {
        pending = library->GetTrackPredicateQuerySchema(
            *core, &owner,
            completion(self, generation, [](SmartPlaylistEditor *sheet, api::TrackPredicateQuerySchema fields) {
                sheet->schema = std::move(fields);
                [sheet bindSchema];
            }));
    } catch (const api::Error &error) {
        [self failed:error.Result() message:Text(error.what())];
    }
}
- (void)bindSchema {
    if (schema.fields.empty() || schema.orders.empty()) {
        [self setPhase:Phase::Retry];
        [self status:@"This library has no editable fields or sort orders." error:YES];
        return;
    }
    BOOL initial = incoming.has_value() || !draft.root;
    if (incoming) {
        draft.Load(*incoming, schema);
        incoming.reset();
    } else if (!draft.root) {
        draft.Load({api::Predicate::MatchAll(), schema.orders.front(), 0}, schema);
    }
    [orders removeAllItems];
    for (auto order : schema.orders) {
        [orders addItemWithTitle:orderName(order)];
        orders.lastItem.tag = order;
    }
    if (![orders selectItemWithTag:draft.order]) {
        [orders selectItem:nil];
    }
    limited.state = draft.limited ? NSControlStateValueOn : NSControlStateValueOff;
    limit.stringValue = Text(draft.limit);
    [rules reload];
    [self setPhase:Phase::Ready];
    if (initial) {
        [self.window makeFirstResponder:name];
        [name selectText:nil];
    }
    [self validateAndCount:YES];
}
- (void)changeOwner:(id)sender {
    if (phase == Phase::Ready) {
        source =
            owners.selectedTag == allSourcesTag ? std::nullopt : std::optional<int32_t>(owners.selectedTag);
        [self loadSchema];
    }
}
- (void)refresh:(id)sender {
    if (phase == Phase::Reload) {
        [self loadDefinition];
    } else if (phase == Phase::Retry || phase == Phase::Ready) {
        [self loadSchema];
    }
}
- (NSString *)trimmedName {
    return [name.stringValue stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];
}
- (void)changed:(id)sender {
    if (phase != Phase::Ready || ![self current]) {
        return;
    }
    if (sender == orders) {
        draft.order = static_cast<mc_track_search_order>(orders.selectedTag);
    }
    draft.limited = limited.state == NSControlStateValueOn;
    draft.limit = limit.stringValue.UTF8String;
    limit.enabled = draft.limited;
    [self validateAndCount:NO];
}
- (void)controlTextDidChange:(NSNotification *)note {
    [self changed:note.object];
}
- (void)validateAndCount:(BOOL)immediate {
    [self cancelPending];
    api::TrackPredicateQuery query;
    const smart::Rule *invalid = nullptr;
    auto error = draft.Build(schema, query, invalid);
    [rules markInvalid:invalid];
    save.enabled = !error && self.trimmedName.length;
    if (error) {
        NSString *detail = validationMessage(error);
        if (std::wstring_view(error) == L"smart_unsupported") {
            [self setPhase:identity ? Phase::Reload : Phase::Retry];
        } else if (invalid && std::wstring_view(error) == L"smart_bad_number") {
            auto spec = schema.FindTest(invalid->field, invalid->op);
            if (spec && spec->operand == MC_OPERAND_UTC_SECONDS) {
                detail = @"Choose a date and time.";
            } else if (spec && spec->operand == MC_OPERAND_RATING) {
                detail = @"Choose a rating.";
            } else if (spec) {
                detail = [NSString
                    stringWithFormat:@"Enter a whole number from %lld to %lld.", spec->minimum, spec->maximum];
            }
        }
        [self status:detail error:YES];
        return;
    }
    [self status:@"Counting matches…" error:NO];
    if (immediate) {
        [self countMatches];
    } else {
        __weak SmartPlaylistEditor *weak = self;
        uint64_t version = generation;
        timer = [NSTimer scheduledTimerWithTimeInterval:countDelay
                                                repeats:NO
                                                  block:^(NSTimer *) {
                                                      SmartPlaylistEditor *sheet = weak;
                                                      if ([sheet accept:version]) {
                                                          [sheet countMatches];
                                                      }
                                                  }];
    }
}
- (void)countMatches {
    api::TrackPredicateQuery query;
    const smart::Rule *invalid = nullptr;
    if (draft.Build(schema, query, invalid)) {
        return;
    }
    auto owner = [self queryOwner];
    try {
        pending = library->OpenTrackPredicateQuery(
            *core, &owner, query,
            completion(self, generation, [](SmartPlaylistEditor *sheet, api::TrackList list) {
                auto count = list.Size();
                NSString *text = [NSString
                    stringWithFormat:@"%zu %@%@", count, count == 1 ? @"track matches" : @"tracks match",
                                     sheet.trimmedName.length ? @"" : @"  ·  Enter a playlist name."];
                [sheet status:text error:NO];
            }));
    } catch (const api::Error &error) {
        [self failed:error.Result() message:Text(error.what())];
    }
}
- (void)save:(id)sender {
    if (![self current] || phase != Phase::Ready || !save.enabled || !self.trimmedName.length) {
        return;
    }
    api::TrackPredicateQuery query;
    const smart::Rule *invalid = nullptr;
    if (draft.Build(schema, query, invalid)) {
        [self validateAndCount:NO];
        return;
    }
    [self cancelPending];
    [self setPhase:Phase::Saving];
    [self status:@"Saving playlist…" error:NO];
    NSString *title = self.trimmedName;
    auto owner = [self queryOwner];
    mc_playlist_create_options options{title.UTF8String, owner.ownership, owner.source_id};
    auto done = completion(self, generation, [](SmartPlaylistEditor *sheet, int64_t saved) {
        Browser *host = sheet->browser;
        auto owner = sheet->source;
        [sheet invalidate];
        [host openSavedPlaylist:saved owner:owner];
    });
    try {
        pending = identity ? library->UpdateSmartPlaylist(*core, identity, revision, options, query, done)
                           : library->CreateSmartPlaylist(*core, options, query, done);
    } catch (const api::Error &error) {
        [self failed:error.Result() message:Text(error.what())];
    }
}
@end
