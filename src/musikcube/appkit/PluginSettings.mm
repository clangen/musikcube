#import "Browser.h"
#include <shared/ServerSettings.h>
#include <shared/advanced-settings.h>
#include <shared/LocalDaemon.h>
#include <algorithm>
#include <cmath>

@interface PluginSettingsView : NSStackView {
    api::Context *context;
    std::vector<api::PluginInfo> plugins;
    std::vector<api::SettingField> fields;
    NSPopUpButton *picker;
    NSButton *enabled;
    NSScrollView *scroll;
    NSLayoutConstraint *scrollWidth, *scrollHeight;
    NSGridView *grid;
    NSTextField *feedback;
}
- (instancetype)initWithContext:(api::Context &)runtime;
@end

static constexpr CGFloat minimumFormWidth = 540;
static constexpr CGFloat formInset = 12;
static constexpr CGFloat sectionGap = 12;
static constexpr CGFloat fieldGap = 10;
static constexpr CGFloat editorWidth = 170;
static constexpr CGFloat serverFieldWidth = 136;
static constexpr CGFloat scrollbarAllowance = 20;
static constexpr int maxDecimalPlaces = 15;
static constexpr CGFloat maxFormHeight = 260;
static constexpr CGFloat maxAdvancedHeight = 420;

static NSString *settingTitle(const std::string &key) {
    static NSDictionary *spellings = @{
        @"http" : @"HTTP",
        @"websocket" : @"WebSocket",
        @"ipv6" : @"IPv6",
        @"m3u" : @"M3U",
        @"secs" : @"(seconds)"
    };
    NSMutableArray *words = [NSMutableArray array];
    for (NSString *word in [Text(key) componentsSeparatedByString:@"_"]) {
        [words addObject:spellings[word] ?: (words.count ? word : word.capitalizedString)];
    }
    return [words componentsJoinedByString:@" "];
}

/* allow unfinished numbers during editing. Set and Return validate the complete value and range. */
@interface PluginNumberFormatter : NSFormatter
@property(nonatomic) BOOL negative;
@property(nonatomic) BOOL fractional;
@end

@implementation PluginNumberFormatter
- (NSString *)stringForObjectValue:(id)value {
    return [value description];
}
- (BOOL)getObjectValue:(id *)value forString:(NSString *)text errorDescription:(NSString **)error {
    if (value) {
        *value = text;
    }
    return YES;
}
- (BOOL)isPartialStringValid:(NSString *)text
            newEditingString:(NSString **)replacement
            errorDescription:(NSString **)error {
    bool point = false;
    for (NSUInteger i = 0; i < text.length; ++i) {
        unichar c = [text characterAtIndex:i];
        if (c == '-' && i == 0 && self.negative) {
            continue;
        }
        if (c == '.' && self.fractional && !point) {
            point = true;
        } else if (c < '0' || c > '9') {
            return NO;
        }
    }
    return YES;
}
@end

static void displayValue(NSControl *editor, const api::SettingField &field) {
    if (auto flag = std::get_if<bool>(&field.value)) {
        ((NSButton *)editor).state = *flag ? NSControlStateValueOn : NSControlStateValueOff;
    } else if (auto integer = std::get_if<int32_t>(&field.value)) {
        editor.stringValue = Text(std::to_string(*integer));
    } else if (auto number = std::get_if<double>(&field.value)) {
        editor.stringValue =
            [NSString stringWithFormat:@"%.*f", std::clamp(field.precision, 0, maxDecimalPlaces), *number];
    } else {
        NSString *text = Text(std::get<std::string>(field.value));
        if (field.choices.empty()) {
            editor.stringValue = text;
        } else {
            [(NSPopUpButton *)editor selectItemAtIndex:[(NSPopUpButton *)editor indexOfItemWithTitle:text]];
        }
    }
}

static std::optional<api::SettingValue> readValue(NSControl *editor, const api::SettingField &field) {
    if (std::holds_alternative<bool>(field.value)) {
        return ((NSButton *)editor).state == NSControlStateValueOn;
    }
    if (!field.choices.empty()) {
        NSInteger index = ((NSPopUpButton *)editor).indexOfSelectedItem;
        if (index < 0 || size_t(index) >= field.choices.size()) {
            return std::nullopt;
        }
        return field.choices[index];
    }
    NSString *text = editor.stringValue;
    if (std::holds_alternative<std::string>(field.value)) {
        if (!text.length && !field.allowEmpty) {
            return std::nullopt;
        }
        return std::string(text.UTF8String, [text lengthOfBytesUsingEncoding:NSUTF8StringEncoding]);
    }
    NSScanner *scanner = [NSScanner scannerWithString:text];
    scanner.charactersToBeSkipped = nil;
    if (std::holds_alternative<int32_t>(field.value)) {
        long long value;
        if ([scanner scanLongLong:&value] && scanner.isAtEnd && value >= field.minimum &&
            value <= field.maximum) {
            return int32_t(value);
        }
    } else {
        double value;
        if ([scanner scanDouble:&value] && scanner.isAtEnd && std::isfinite(value) && value >= field.minimum &&
            value <= field.maximum) {
            return value;
        }
    }
    return std::nullopt;
}

static NSControl *settingEditor(const api::SettingField &field, NSString *name, BOOL masked) {
    NSControl *editor;
    if (std::holds_alternative<bool>(field.value)) {
        editor = [NSButton checkboxWithTitle:name target:nil action:nil];
    } else if (!field.choices.empty()) {
        auto popup = [NSPopUpButton new];
        for (const auto &choice : field.choices) {
            [popup.menu addItemWithTitle:Text(choice) action:nil keyEquivalent:@""];
        }
        [popup.widthAnchor constraintGreaterThanOrEqualToConstant:editorWidth].active = YES;
        editor = popup;
    } else {
        NSTextField *input = masked ? [NSSecureTextField new] : [NSTextField new];
        if (!std::holds_alternative<std::string>(field.value)) {
            PluginNumberFormatter *format = [PluginNumberFormatter new];
            format.negative = field.minimum < 0;
            format.fractional = std::holds_alternative<double>(field.value);
            input.formatter = format;
        }
        input.usesSingleLineMode = YES;
        [input.widthAnchor constraintEqualToConstant:editorWidth].active = YES;
        editor = input;
    }
    editor.identifier = editor.toolTip = Text(field.key);
    [editor setAccessibilityLabel:name];
    displayValue(editor, field);
    return editor;
}

@implementation PluginSettingsView
- (instancetype)initWithContext:(api::Context &)runtime {
    self = [super initWithFrame:NSZeroRect];
    if (!self) {
        return nil;
    }
    context = &runtime;
    plugins = api::ListPlugins(runtime);
    /* applying the server plugin settings would reopen the daemon's ports. */
    if (musik::cube::daemon::Enabled(api::Settings(MC_SETTINGS_APPLICATION))) {
        plugins.erase(std::remove_if(plugins.begin(), plugins.end(), [](const auto &plugin) {
            return plugin.id == musik::cube::daemon::PluginGuid;
        }), plugins.end());
    }
    self.orientation = NSUserInterfaceLayoutOrientationVertical;
    self.alignment = NSLayoutAttributeLeading;
    self.spacing = sectionGap;
    picker = [NSPopUpButton new];
    picker.target = self;
    picker.action = @selector(loadPlugin:);
    picker.identifier = @"pluginPicker";
    [picker setAccessibilityLabel:@"Plugin"];
    for (const auto &plugin : plugins) {
        /* menu items preserve distinct entries with the same display name. */
        NSMenuItem *item =
            [picker.menu addItemWithTitle:Text(plugin.name.empty() ? plugin.filename : plugin.name)
                                   action:nil
                            keyEquivalent:@""];
        item.toolTip = Text(plugin.filename);
    }
    [self addArrangedSubview:picker];

    scroll = [NSScrollView new];
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.borderType = NSBezelBorder;
    scrollWidth = [scroll.widthAnchor constraintEqualToConstant:minimumFormWidth];
    scrollHeight = [scroll.heightAnchor constraintEqualToConstant:maxFormHeight];
    [self addArrangedSubview:scroll];
    enabled = [NSButton checkboxWithTitle:@"Enable on next launch" target:self action:@selector(togglePlugin:)];
    enabled.identifier = @"pluginEnabled";
    [self addArrangedSubview:enabled];
    feedback = [NSTextField wrappingLabelWithString:@""];
    feedback.textColor = NSColor.systemRedColor;
    feedback.identifier = @"pluginError";
    feedback.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    [self addArrangedSubview:feedback];
    [NSLayoutConstraint activateConstraints:@[
        scrollWidth, scrollHeight, [picker.widthAnchor constraintEqualToAnchor:scroll.widthAnchor],
        [feedback.widthAnchor constraintEqualToAnchor:scroll.widthAnchor]
    ]];
    [picker setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [picker setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    if (plugins.empty()) {
        [picker addItemWithTitle:@"No plugins installed"];
        picker.enabled = enabled.enabled = NO;
    }
    [picker selectItemAtIndex:0];
    [self loadPlugin:nil];
    return self;
}
- (void)showError:(NSString *)text {
    feedback.stringValue = text ?: @"";
    feedback.toolTip = text;
    feedback.hidden = !text.length;
    FitSettingsPanel(self, self.window);
}
- (void)togglePlugin:(NSButton *)sender {
    auto &plugin = plugins.at(picker.indexOfSelectedItem);
    bool selected = sender.state == NSControlStateValueOn;
    auto result = api::SetPluginEnabled(*context, plugin.filename, selected);
    if (result == MC_OK) {
        plugin.enabled = selected;
        [self showError:nil];
    } else {
        sender.state = plugin.enabled;
        [self showError:Text(api::Error(result).what())];
    }
}
- (NSGridView *)form {
    NSMutableArray *rows = [NSMutableArray array];
    for (const auto &field : fields) {
        NSString *name = settingTitle(field.key);
        BOOL masked = [Text(field.key) localizedCaseInsensitiveContainsString:@"password"];
        NSControl *editor = settingEditor(field, name, masked);
        editor.target = self;
        editor.action = @selector(save:);
        editor.tag = rows.count;
        if (std::holds_alternative<bool>(field.value)) {
            [rows addObject:@[ editor, NSGridCell.emptyContentView, NSGridCell.emptyContentView ]];
            continue;
        }
        NSTextField *label = SettingsLabel(name);
        label.toolTip = Text(field.key);
        NSView *submit = NSGridCell.emptyContentView;
        if (field.choices.empty()) {
            NSButton *button = [NSButton buttonWithTitle:@"Set" target:self action:@selector(save:)];
            button.tag = rows.count;
            button.identifier = [@"set." stringByAppendingString:Text(field.key)];
            [button setAccessibilityLabel:[@"Set " stringByAppendingString:name]];
            submit = button;
        }
        [rows addObject:@[ label, editor, submit ]];
    }
    NSGridView *form = [NSGridView gridViewWithViews:rows];
    for (NSInteger i = 0; i < form.numberOfRows; ++i) {
        if (std::holds_alternative<bool>(fields[i].value)) {
            [[form rowAtIndex:i] mergeCellsInRange:NSMakeRange(0, 3)];
        }
    }
    form.xPlacement = NSGridCellPlacementLeading;
    form.rowSpacing = fieldGap;
    form.columnSpacing = fieldGap;
    form.yPlacement = NSGridCellPlacementCenter;
    return form;
}
- (void)loadPlugin:(id)sender {
    fields.clear();
    feedback.hidden = YES;
    NSString *empty = @"This plugin has no configurable settings.";
    if (!plugins.empty()) {
        const auto &plugin = plugins.at(picker.indexOfSelectedItem);
        enabled.state = plugin.enabled;
        if (plugin.id.empty()) {
            empty = @"Enable this plugin and reopen musikcube to load its settings.";
        } else {
            try {
                if (auto settings = api::ReadPluginSettings(*context, plugin.id)) {
                    fields = std::move(*settings);
                    std::stable_partition(fields.begin(), fields.end(), [](const auto &field) {
                        return !std::holds_alternative<bool>(field.value);
                    });
                }
            } catch (const std::exception &error) {
                empty = [@"Could not load settings. " stringByAppendingString:Text(error.what())];
            }
        }
    }
    NSView *document = [NSView new];
    grid = fields.empty() ? nil : [self form];
    NSView *body = grid;
    if (!grid) {
        NSTextField *label = [NSTextField wrappingLabelWithString:empty];
        label.preferredMaxLayoutWidth = minimumFormWidth - scrollbarAllowance - 2 * formInset;
        label.textColor = NSColor.secondaryLabelColor;
        body = label;
    }
    NSSize size = body.fittingSize;
    CGFloat height = ceil(size.height) + 2 * formInset;
    /* measure the whole grid, including the longest menu choices and Set buttons.
    very wide third-party forms can still scroll on a smaller display. */
    CGFloat width = std::max(minimumFormWidth - scrollbarAllowance, ceil(size.width) + 2 * formInset);
    NSScreen *screen = self.window.screen ?: NSScreen.mainScreen;
    CGFloat available = NSWidth(screen.visibleFrame) - 2 * appkit::panelMargin;
    CGFloat desired = std::max(width + scrollbarAllowance, picker.intrinsicContentSize.width);
    scrollWidth.constant = std::min(desired, std::max(minimumFormWidth, available));
    feedback.preferredMaxLayoutWidth = scrollWidth.constant;
    document.frame = NSMakeRect(0, 0, width, height);
    body.frame = NSMakeRect(grid ? formInset : (width - size.width) / 2, formInset, size.width, size.height);
    [document addSubview:body];
    scroll.documentView = document;
    scrollHeight.constant = std::min(maxFormHeight, height + 2);
    if (self.window) {
        FitSettingsPanel(self, self.window);
        [self.window layoutIfNeeded];
    }
    [document scrollPoint:NSMakePoint(0, NSHeight(document.bounds))];
}
- (void)save:(NSControl *)sender {
    auto &field = fields.at(sender.tag);
    NSInteger column = std::holds_alternative<bool>(field.value) ? 0 : 1;
    NSControl *editor = (NSControl *)[grid cellAtColumnIndex:column rowIndex:sender.tag].contentView;
    auto value = readValue(editor, field);
    if (!value) {
        displayValue(editor, field);
        NSString *message = [@"Invalid value for " stringByAppendingString:settingTitle(field.key)];
        if (std::holds_alternative<int32_t>(field.value)) {
            message = [NSString
                stringWithFormat:@"Enter a whole number from %.0f to %.0f.", field.minimum, field.maximum];
        } else if (std::holds_alternative<std::string>(field.value) && !field.allowEmpty) {
            message = [settingTitle(field.key) stringByAppendingString:@" requires a value."];
        }
        [self showError:message];
        return;
    }
    const auto &plugin = plugins.at(picker.indexOfSelectedItem);
    auto result = api::WritePluginSetting(*context, plugin.id, field.key, *value);
    if (result != MC_OK) {
        displayValue(editor, field);
        [self showError:Text(api::Error(result).what())];
        return;
    }
    field.value = std::move(*value);
    displayValue(editor, field);
    result = api::ApplyPluginSettings(*context, plugin.id);
    if (result == MC_OK) {
        [self showError:nil];
    } else {
        [self showError:[@"Saved, but could not apply changes. "
                            stringByAppendingString:Text(api::Error(result).what())]];
    }
}
@end

@interface SettingsForm : NSStackView {
    NSTextField *feedback;
}
- (void)addActionsWithWidth:(NSLayoutDimension *)width errorIdentifier:(NSString *)identifier;
- (void)showError:(NSString *)message field:(NSControl *)field;
@end

@implementation SettingsForm
- (void)addActionsWithWidth:(NSLayoutDimension *)width errorIdentifier:(NSString *)identifier {
    feedback = [NSTextField wrappingLabelWithString:@""];
    feedback.identifier = identifier;
    feedback.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    feedback.textColor = NSColor.systemRedColor;
    feedback.hidden = YES;
    [self addArrangedSubview:feedback];
    [feedback.widthAnchor constraintEqualToAnchor:width].active = YES;
    NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelOperation:)];
    cancel.keyEquivalent = @"\e";
    cancel.identifier = @"cancel";
    NSButton *apply = [NSButton buttonWithTitle:@"Apply" target:self action:@selector(apply:)];
    apply.keyEquivalent = @"\r";
    apply.identifier = @"apply";
    NSStackView *buttons = [NSStackView stackViewWithViews:@[ [NSView new], cancel, apply ]];
    [self addArrangedSubview:buttons];
    [buttons.widthAnchor constraintEqualToAnchor:width].active = YES;
}
- (void)cancelOperation:(id)sender {
    [self.window close];
}
- (void)showError:(NSString *)message field:(NSControl *)field {
    feedback.stringValue = message;
    feedback.hidden = NO;
    FitSettingsPanel(self, self.window);
    if (field) {
        [self.window makeFirstResponder:field];
        [(NSTextField *)field selectText:nil];
    }
}
@end


/* these settings belong to the local server even when a remote tab is selected. */
@interface ServerSettingsView : SettingsForm {
    api::Context *context;
    std::vector<api::SettingField> fields;
    NSDictionary<NSString *, NSControl *> *editors;
    NSButton *incoming;
    BOOL pendingApply;
}
- (instancetype)initWithContext:(api::Context &)runtime;
@end

@implementation ServerSettingsView
- (instancetype)initWithContext:(api::Context &)runtime {
    self = [super initWithFrame:NSZeroRect];
    if (!self) {
        return nil;
    }
    context = &runtime;
    auto settings = api::ReadPluginSettings(runtime, musik::cube::daemon::PluginGuid);
    if (!settings) {
        return nil;
    }
    fields = std::move(*settings);
    self.orientation = NSUserInterfaceLayoutOrientationVertical;
    self.alignment = NSLayoutAttributeLeading;
    self.spacing = sectionGap;

    auto check = [](NSString *title) { return [NSButton checkboxWithTitle:title target:nil action:nil]; };
    auto number = [](NSString *label) {
        NSTextField *input = [NSTextField new];
        input.formatter = [PluginNumberFormatter new];
        input.usesSingleLineMode = YES;
        [input setAccessibilityLabel:label];
        [input.widthAnchor constraintEqualToConstant:serverFieldWidth].active = YES;
        return input;
    };
    NSString *cache = @"Transcoded files to keep in cache";
    NSString *limit = @"Maximum simultaneous transcodes";
    NSSecureTextField *password = [NSSecureTextField new];
    [password setAccessibilityLabel:@"Password"];
    [password.widthAnchor constraintEqualToConstant:serverFieldWidth].active = YES;
    incoming = check(@"Allow incoming remote connections");
    incoming.identifier = @"allowIncoming";
    editors = @{
        @(musik::serverprefs::MetadataEnabled) : incoming,
        @(musik::serverprefs::MetadataPort) : number(@"Metadata port"),
        @(musik::serverprefs::AudioEnabled) : incoming,
        @(musik::serverprefs::AudioPort) : number(@"Audio port"),
        @(musik::serverprefs::Password) : password,
        @(musik::serverprefs::UseIpv6) : check(@"Use IPv6"),
        @(musik::serverprefs::CacheCount) : number(cache),
        @(musik::serverprefs::ActiveTranscodeLimit) : number(limit),
        @(musik::serverprefs::SynchronousTranscoding) : check(@"Finish transcoding before streaming")
    };
    int listeners = 0;
    for (NSString *key in editors) {
        auto field =
            std::find_if(fields.begin(), fields.end(), [&](const auto &f) { return f.key == key.UTF8String; });
        NSControl *editor = editors[key];
        if (field == fields.end() || !field->choices.empty() ||
            [editor isKindOfClass:NSButton.class] != std::holds_alternative<bool>(field->value) ||
            (editor == password) != std::holds_alternative<std::string>(field->value) ||
            std::holds_alternative<double>(field->value)) {
            return nil;
        }
        if (editor == incoming) {
            listeners += std::get<bool>(field->value);
        } else {
            editor.identifier = key;
            displayValue(editor, *field);
        }
    }

    /* Plugins can enable either listener independently. preserve that choice until the user clicks. */
    if (listeners == 1) {
        incoming.allowsMixedState = YES;
        incoming.state = NSControlStateValueMixed;
        incoming.target = self;
        incoming.action = @selector(resolveMixedState:);
    } else {
        incoming.state = listeners ? NSControlStateValueOn : NSControlStateValueOff;
    }
    [self addArrangedSubview:incoming];

    NSGridView *grid = SettingsGrid(@[
        @[ SettingsLabel(@"Metadata port"), editors[@(musik::serverprefs::MetadataPort)] ],
        @[ SettingsLabel(@"Audio port"), editors[@(musik::serverprefs::AudioPort)] ],
        @[ SettingsLabel(@"Password"), password ],
        @[ SettingsLabel(cache), editors[@(musik::serverprefs::CacheCount)] ],
        @[ SettingsLabel(limit), editors[@(musik::serverprefs::ActiveTranscodeLimit)] ]
    ]);
    [self addArrangedSubview:grid];
    NSStackView *options =
        [NSStackView stackViewWithViews:@[ editors[@(musik::serverprefs::UseIpv6)], editors[@(musik::serverprefs::SynchronousTranscoding)] ]];
    options.orientation = NSUserInterfaceLayoutOrientationVertical;
    options.alignment = NSLayoutAttributeLeading;
    options.spacing = 8;
    [self addArrangedSubview:options];
    [options.widthAnchor constraintEqualToAnchor:grid.widthAnchor].active = YES;

    [self addActionsWithWidth:grid.widthAnchor errorIdentifier:@"serverError"];
    return self;
}
- (void)resolveMixedState:(NSButton *)sender {
    sender.allowsMixedState = NO;
    sender.state = NSControlStateValueOn;
    sender.action = nil;
    sender.target = nil;
}
- (void)apply:(id)sender {
    /* the batch borrows its keys and text until the write returns. */
    auto draft = fields;
    std::vector<mc_setting_entry> changes;
    for (auto &field : draft) {
        NSControl *editor = editors[Text(field.key)];
        if (!editor || (editor == incoming && incoming.state == NSControlStateValueMixed)) {
            continue;
        }
        auto value = readValue(editor, field);
        if (!value) {
            NSString *message = [NSString
                stringWithFormat:@"Enter a whole number from %.0f to %.0f.", field.minimum, field.maximum];
            [self showError:message field:editor];
            return;
        }
        if (*value != field.value) {
            field.value = std::move(*value);
            changes.push_back(std::visit(
                [&](const auto &data) { return api::Setting(field.key.c_str(), data); }, field.value));
        }
    }
    if (incoming.state == NSControlStateValueOn &&
        editors[@(musik::serverprefs::MetadataPort)].intValue == editors[@(musik::serverprefs::AudioPort)].intValue) {
        [self showError:@"Choose different ports for metadata and audio streaming."
                  field:editors[@(musik::serverprefs::AudioPort)]];
        return;
    }
    if (!changes.empty()) {
        if (api::WritePluginSettings(*context, musik::cube::daemon::PluginGuid, changes) != MC_OK) {
            [self showError:@"Could not save the server settings. Check the values and try again." field:nil];
            return;
        }
        fields = std::move(draft);
        pendingApply = YES;
    }
    /* applying restarts the listeners. retry a failed restart, but leave unchanged settings alone. */
    if (pendingApply && api::ApplyPluginSettings(*context, musik::cube::daemon::PluginGuid) != MC_OK) {
        [self showError:@"Settings were saved. Check that the ports are available and try Apply again."
                  field:nil];
        return;
    }
    [self.window close];
}
@end

/* keep the first row at the top as the list grows and shrinks. */
@interface SettingsDocument : NSView
@end
@implementation SettingsDocument
- (BOOL)isFlipped {
    return YES;
}
@end

@interface AdvancedSettingsView : SettingsForm {
    std::vector<settings::Field<const char *>> fields;
    NSMutableDictionary<NSString *, NSControl *> *editors;
    NSSearchField *search;
    NSGridView *grid;
    NSTextField *empty;
}
@end

@implementation AdvancedSettingsView
- (instancetype)init {
    self = [super initWithFrame:NSZeroRect];
    if (!self) {
        return nil;
    }
    fields = settings::AdvancedFields<const char *>([](const wchar_t *, const char *title) { return title; });
    self.orientation = NSUserInterfaceLayoutOrientationVertical;
    self.alignment = NSLayoutAttributeLeading;
    self.spacing = sectionGap;
    search = [NSSearchField new];
    search.identifier = @"advancedSearch";
    search.placeholderString = @"Filter by setting name or key";
    search.sendsSearchStringImmediately = YES;
    search.target = self;
    search.action = @selector(filter:);
    [self addArrangedSubview:search];

    editors = [NSMutableDictionary dictionary];
    NSMutableArray *rows = [NSMutableArray array];
    for (const auto &field : fields) {
        NSString *title = Text(field.label);
        NSString *key = Text(field.key);
        NSControl *editor = settingEditor(field, title, field.masked);
        editors[key] = editor;
        bool toggle = std::holds_alternative<bool>(field.value);
        if (toggle) {
            editor.target = self;
            editor.action = @selector(updateDependencies:);
        }
        NSTextField *caption = [NSTextField labelWithString:key];
        caption.font = [NSFont monospacedSystemFontOfSize:NSFont.smallSystemFontSize
                                                   weight:NSFontWeightRegular];
        caption.textColor = NSColor.secondaryLabelColor;
        NSView *label = toggle ? editor : [NSTextField labelWithString:title];
        NSStackView *name = [NSStackView stackViewWithViews:@[ label, caption ]];
        name.orientation = NSUserInterfaceLayoutOrientationVertical;
        name.alignment = NSLayoutAttributeLeading;
        name.spacing = 1;
        [rows addObject:@[ name, toggle ? NSGridCell.emptyContentView : editor ]];
    }
    [self updateDependencies:nil];
    grid = [NSGridView gridViewWithViews:rows];
    grid.xPlacement = NSGridCellPlacementLeading;
    grid.yPlacement = NSGridCellPlacementCenter;
    grid.rowSpacing = fieldGap;
    grid.columnSpacing = sectionGap;

    /* keep the search box and actions still when the result count changes. */
    NSScrollView *scroll = [NSScrollView new];
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    scroll.drawsBackground = NO;
    [self addArrangedSubview:scroll];
    NSView *body = [SettingsDocument new];
    body.translatesAutoresizingMaskIntoConstraints = NO;
    scroll.documentView = body;
    grid.translatesAutoresizingMaskIntoConstraints = NO;
    [body addSubview:grid];
    empty = [NSTextField labelWithString:@"No matching settings"];
    empty.textColor = NSColor.secondaryLabelColor;
    empty.translatesAutoresizingMaskIntoConstraints = NO;
    empty.hidden = YES;
    [body addSubview:empty];

    NSSize size = grid.fittingSize;
    NSLayoutConstraint *height =
        [scroll.heightAnchor constraintEqualToConstant:ceil(size.height) + 2 * fieldGap];
    height.priority = NSLayoutPriorityDefaultHigh;
    NSClipView *clip = scroll.contentView;
    NSLayoutConstraint *fit = [body.heightAnchor constraintEqualToAnchor:clip.heightAnchor];
    fit.priority = NSLayoutPriorityDefaultLow;
    [NSLayoutConstraint activateConstraints:@[
        [scroll.widthAnchor constraintEqualToConstant:ceil(size.width) + scrollbarAllowance + 2 * formInset],
        [scroll.heightAnchor constraintLessThanOrEqualToConstant:maxAdvancedHeight], height,
        [body.leadingAnchor constraintEqualToAnchor:clip.leadingAnchor],
        [body.topAnchor constraintEqualToAnchor:clip.topAnchor],
        [body.widthAnchor constraintEqualToAnchor:clip.widthAnchor], fit,
        [grid.topAnchor constraintEqualToAnchor:body.topAnchor constant:fieldGap],
        [grid.leadingAnchor constraintEqualToAnchor:body.leadingAnchor constant:formInset],
        [body.bottomAnchor constraintGreaterThanOrEqualToAnchor:grid.bottomAnchor constant:fieldGap],
        [empty.centerXAnchor constraintEqualToAnchor:body.centerXAnchor],
        [empty.centerYAnchor constraintEqualToAnchor:body.centerYAnchor],
        [search.widthAnchor constraintEqualToAnchor:scroll.widthAnchor]
    ]];
    [self addActionsWithWidth:scroll.widthAnchor errorIdentifier:@"advancedError"];
    return self;
}
- (void)updateDependencies:(id)sender {
    for (const auto &field : fields) {
        if (!field.enabledBy.empty()) {
            NSButton *parent = (NSButton *)editors[Text(field.enabledBy)];
            editors[Text(field.key)].enabled = parent.state == NSControlStateValueOn;
        }
    }
}
- (void)filter:(id)sender {
    NSString *query = search.stringValue;
    BOOL matches = NO;
    for (size_t i = 0; i < fields.size(); ++i) {
        const auto &field = fields[i];
        BOOL show = !query.length || [Text(field.key) localizedCaseInsensitiveContainsString:query] ||
                    [Text(field.label) localizedCaseInsensitiveContainsString:query];
        [grid rowAtIndex:i].hidden = !show;
        matches |= show;
    }
    empty.hidden = matches;
    [self.window layoutIfNeeded];
    [grid.superview scrollPoint:NSZeroPoint];
}
- (void)apply:(id)sender {
    std::vector<api::SettingValue> draft;
    for (const auto &field : fields) {
        NSControl *editor = editors[Text(field.key)];
        auto value = readValue(editor, field);
        if (!value) {
            search.stringValue = @"";
            [self filter:nil];
            NSString *message = [NSString stringWithFormat:@"%@ requires a whole number from %.0f to %.0f.",
                                                           Text(field.label), field.minimum, field.maximum];
            [self showError:message field:editor];
            [editor scrollRectToVisible:editor.bounds];
            return;
        }
        draft.push_back(std::move(*value));
    }
    try {
        settings::SaveAdvanced(fields, draft);
        [self.window close];
    } catch (const std::exception &error) {
        [self showError:[@"Could not save advanced settings. " stringByAppendingString:Text(error.what())]
                  field:nil];
    }
}
@end

@implementation Browser (PluginSettings)
- (void)advancedSettings:(id)sender {
    try {
        [self settings:@"Advanced" view:[AdvancedSettingsView new]];
    } catch (const std::exception &error) {
        [self presentError:Text(error.what())];
    }
}
- (void)serverSettings:(id)sender {
    try {
        ServerSettingsView *view = [[ServerSettingsView alloc] initWithContext:*core];
        if (view) {
            [self settings:@"Local Server" view:view];
        } else {
            [self presentError:@"Server settings unavailable. Check that the Remote Server plugin is enabled."];
        }
    } catch (const std::exception &error) {
        [self presentError:Text(error.what())];
    }
}
- (void)plugins:(id)sender {
    try {
        [self settings:@"Plugin" view:[[PluginSettingsView alloc] initWithContext:*core]];
    } catch (const std::exception &error) {
        [self presentError:Text(error.what())];
    }
}
@end
