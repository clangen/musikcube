#import "Browser.h"
#import "SmartRuleTable.h"

namespace {
constexpr NSTimeInterval countDelay = 0.3;
constexpr NSTimeInterval loadingDelay = 0.15;
constexpr NSInteger allSourcesTag = -1;
constexpr CGFloat minimumWidth = 760;
constexpr CGFloat sheetHeight = 412;
constexpr CGFloat sheetMargin = 16;
constexpr CGFloat controlGap = 8;
constexpr CGFloat minimumNameWidth = 180;
constexpr CGFloat limitWidth = 90;
constexpr CGFloat minimumFooterHeight = 54;
constexpr CGFloat rulesTopGap = 12;
constexpr CGFloat minimumButtonWidth = 90;
constexpr CGFloat minimumMessageWidth = 260;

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
    __weak NSWindow *pendingParent;
    /* the browser invalidates its editor before replacing either handle. */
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
    NSWindow *panel = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, minimumWidth, sheetHeight)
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
        NSFont *font = [NSFont systemFontOfSize:appkit::bodyFontSize];
        auto configure = [&](NSControl *control, NSString *key, NSString *label, SEL action = nullptr) {
            control.controlSize = NSControlSizeSmall;
            control.font = font;
            control.identifier = key;
            control.accessibilityLabel = label;
            if (action) {
                control.target = self;
                control.action = action;
            }
        };
        auto label = [&](NSString *title) {
            NSTextField *text = SettingsLabel(title);
            text.font = font;
            return text;
        };

        name = [NSTextField textFieldWithString:@""];
        name.placeholderString = @"Playlist name";
        name.delegate = self;
        configure(name, @"smartName", @"Playlist name");
        owners = [NSPopUpButton new];
        configure(owners, @"smartOwner", @"Playlist owner", @selector(changeOwner:));
        [owners addItemWithTitle:@"All sources"];
        owners.lastItem.tag = allSourcesTag;
        /* reserve the built-in choice, but don't expand the sheet for arbitrary source paths. */
        [owners.widthAnchor constraintGreaterThanOrEqualToConstant:owners.intrinsicContentSize.width].active =
            YES;
        [owners setContentCompressionResistancePriority:1
                                         forOrientation:NSLayoutConstraintOrientationHorizontal];
        for (const auto &entry : sources) {
            NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:Text(entry.label)
                                                          action:nil
                                                   keyEquivalent:@""];
            item.tag = entry.id;
            [owners.menu addItem:item];
        }
        orders = [NSPopUpButton new];
        configure(orders, @"smartOrder", @"Order by", @selector(changed:));
        limited = [NSButton checkboxWithTitle:@"Limit to" target:self action:@selector(changed:)];
        configure(limited, @"smartLimited", @"Limit tracks");
        limit = [NSTextField textFieldWithString:Text(draft.limit)];
        limit.delegate = self;
        configure(limit, @"smartLimit", @"Maximum tracks");
        [limit.widthAnchor constraintEqualToConstant:limitWidth].active = YES;

        /* the name and order share the space left after measuring both label columns
        and the complete limit phrase in the current font. */
        NSStackView *limitRow = [NSStackView stackViewWithViews:@[ limited, limit, label(@"tracks") ]];
        NSGridView *form = [NSGridView gridViewWithViews:@[
            @[ label(@"Name"), name, label(@"Owner"), owners ],
            @[ label(@"Order by"), orders, NSGridCell.emptyContentView, limitRow ]
        ]];
        form.columnSpacing = form.rowSpacing = controlGap;
        form.yPlacement = NSGridCellPlacementCenter;
        [form columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
        [form columnAtIndex:2].xPlacement = NSGridCellPlacementTrailing;
        [form cellAtColumnIndex:3 rowIndex:1].xPlacement = NSGridCellPlacementLeading;
        [name.widthAnchor constraintGreaterThanOrEqualToConstant:minimumNameWidth].active = YES;
        [orders setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
        [owners setContentHuggingPriority:2 forOrientation:NSLayoutConstraintOrientationHorizontal];

        auto button = [&](NSString *title, NSString *key, SEL action) {
            auto view = [NSButton buttonWithTitle:title target:self action:action];
            configure(view, key, title);
            [view.widthAnchor constraintGreaterThanOrEqualToConstant:minimumButtonWidth].active = YES;
            return view;
        };
        refresh = button(@"Refresh", @"smartRefresh", @selector(refresh:));
        cancel = button(@"Cancel", @"smartCancel", @selector(cancelOperation:));
        cancel.keyEquivalent = @"\e";
        save = button(@"Save", @"smartSave", @selector(save:));
        save.keyEquivalent = @"\r";
        NSStackView *actions = [NSStackView stackViewWithViews:@[ refresh, cancel, save ]];
        [actions setHuggingPriority:NSLayoutPriorityRequired
                     forOrientation:NSLayoutConstraintOrientationHorizontal];

        message = [NSTextField wrappingLabelWithString:@""];
        configure(message, @"smartMessage", @"Matching tracks");
        [message setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
        [message setContentCompressionResistancePriority:1
                                          forOrientation:NSLayoutConstraintOrientationHorizontal];

        /* a wrapped error can borrow height from the scrollable list of rules.
        leave the controls and their keyboard focus in place when the count changes. */
        NSStackView *footer = [NSStackView stackViewWithViews:@[ message, actions ]];
        footer.spacing = controlGap;
        footer.distribution = NSStackViewDistributionFill;
        footer.alignment = NSLayoutAttributeCenterY;
        footer.edgeInsets = NSEdgeInsetsMake(controlGap, 0, controlGap, 0);

        NSSize formSize = form.fittingSize;
        CGFloat footerWidth = actions.fittingSize.width + controlGap + minimumMessageWidth;
        CGFloat width = std::max(minimumWidth, std::max(formSize.width, footerWidth) + 2 * sheetMargin);
        [panel setContentSize:NSMakeSize(width, sheetHeight)];

        __weak SmartPlaylistEditor *weak = self;
        CGFloat rulesTop = sheetHeight - sheetMargin - formSize.height - rulesTopGap;
        rules = [[SmartRuleTable alloc]
            initWithFrame:NSMakeRect(sheetMargin, minimumFooterHeight, width - 2 * sheetMargin,
                                     rulesTop - minimumFooterHeight)
                    draft:draft
                   schema:schema
                  changed:^{
                      [weak changed:nil];
                  }];

        for (NSView *view in @[ form, rules, footer ]) {
            view.translatesAutoresizingMaskIntoConstraints = NO;
            [body addSubview:view];
        }
        [NSLayoutConstraint activateConstraints:@[
            [form.topAnchor constraintEqualToAnchor:body.topAnchor constant:sheetMargin],
            [form.leadingAnchor constraintEqualToAnchor:body.leadingAnchor constant:sheetMargin],
            [form.trailingAnchor constraintEqualToAnchor:body.trailingAnchor constant:-sheetMargin],
            [rules.leadingAnchor constraintEqualToAnchor:form.leadingAnchor],
            [rules.trailingAnchor constraintEqualToAnchor:form.trailingAnchor],
            [rules.topAnchor constraintEqualToAnchor:form.bottomAnchor constant:rulesTopGap],
            [rules.bottomAnchor constraintEqualToAnchor:footer.topAnchor],
            [footer.leadingAnchor constraintEqualToAnchor:form.leadingAnchor],
            [footer.trailingAnchor constraintEqualToAnchor:form.trailingAnchor],
            [footer.bottomAnchor constraintEqualToAnchor:body.bottomAnchor],
            [footer.heightAnchor constraintGreaterThanOrEqualToConstant:minimumFooterHeight]
        ]];
        panel.initialFirstResponder = name;
    }
    return self;
}

- (void)beginIn:(NSWindow *)parent {
    /* present a populated editor on fast loads. a slow server still needs a
    visible loading state and a cancel button. */
    pendingParent = parent;
    [self performSelector:@selector(presentEditor) withObject:nil afterDelay:loadingDelay];
    [self loadDefinition];
}

- (void)presentEditor {
    NSWindow *parent = pendingParent;
    if (!parent) {
        return;
    }
    pendingParent = nil;
    [NSObject cancelPreviousPerformRequestsWithTarget:self];
    if (![self current] || parent.attachedSheet) {
        [self invalidate];
        return;
    }
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(self.window);
#endif
    [self.window layoutIfNeeded];
    /* keep the draft alive until AppKit finishes dismissing the reusable rows. */
    [parent beginSheet:self.window
        completionHandler:^(NSModalResponse) {
            [self invalidate];
        }];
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
        [NSObject cancelPreviousPerformRequestsWithTarget:self];
        pendingParent = nil;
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
        [browser refreshPlaylists];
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
    [self presentEditor];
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
        [self presentEditor];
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
    if (initial && self.window.sheetParent) {
        [self.window makeFirstResponder:name];
        [name selectText:nil];
    }
    [self validateAndCount:YES];
    [self presentEditor];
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
    /* the first count can run while AppKit presents the sheet. */
    if (pendingParent) {
        [self status:self.trimmedName.length ? @"" : @"Enter a playlist name." error:NO];
    } else {
        [self status:@"Counting matches…" error:NO];
    }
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
