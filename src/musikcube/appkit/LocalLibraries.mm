#import "Browser.h"
#import "LibraryEditor.h"

namespace {
    constexpr CGFloat libraryPaneWidth = 232;
    constexpr CGFloat pathPaneWidth = 400;
    constexpr CGFloat controlSpacing = 10;
    constexpr NSInteger visibleRows = 7;

    using musik::cube::DefaultLocalLibrary;
    using musik::cube::LibraryId;
    using musik::cube::LibrarySettings;

    using Paths = std::vector<std::string>;
    using MusicPaths = std::map<LibraryId, Paths>;

    bool pendingOpen(const musik::cube::SavedLocalLibrary &local) {
        return !local.IsNew() && !appkit::SavedLibraries().IsLocal(local.id);
    }
}

@interface Browser (LocalLibraryEdits)
- (Paths)pathsForLibrary:(LibraryId)identity;
- (NSString *)saveLocalLibraries:(LibrarySettings &)settings paths:(MusicPaths &)changes;
@end

@implementation Browser (LocalLibraryEdits)
- (Paths)pathsForLibrary:(LibraryId)identity {
    return [self localSource:identity].IndexerPaths(*core);
}

- (NSString *)saveLocalLibraries:(LibrarySettings &)settings paths:(MusicPaths &)changes {
    /* only publish new tabs after every open and the settings write succeed.
    the same numeric id can be assigned again if the user cancels after an error. */
    std::map<LibraryId, LocalTab> opened;
    for (const auto &local : settings.locals) {
        const bool opening = settings.IsOpen(local.id) && !appkit::SavedLibraries().IsOpen(local.id);
        if (!localTabs.count(local.id) && (opening || pendingOpen(local) || changes.count(local.id))) {
            try {
                auto candidate = [self openLocalSource:local];
                for (const auto &[identity, tab] : opened) {
                    if (tab.origin.SameLibrary(candidate.origin)) {
                        return @"Two libraries use the same database.";
                    }
                }
                opened.emplace(local.id, std::move(candidate));
            }
            catch (const api::Error &error) {
                NSString *reason = error.Result() == MC_ERROR_INVALID_ARGUMENT
                    ? @"This library is already open or has an invalid database."
                    : Text(error.what());
                return [NSString stringWithFormat:@"Could not open “%@”. %@", Text(local.name), reason];
            }
        }
    }

    const auto result = appkit::SaveLibraries(settings);
    if (result != MC_OK) {
        return result == MC_ERROR_STALE_SNAPSHOT
            ? @"Libraries changed. Reopen the player before editing."
            : @"Could not save libraries. Try again.";
    }
    localTabs.merge(opened);
    [self updateLocalTabs];
    for (const auto &[identity, roots] : changes) {
        const auto applied = localTabs.at(identity).origin.SetIndexerPaths(*core, roots);
        if (applied != MC_OK) {
            NSString *name = appkit::LocalLibraryName(identity);
            if (applied == MC_ERROR_STALE_SNAPSHOT) {
                changes.erase(identity);
                return [NSString stringWithFormat:@"Libraries saved. Directories for %@ changed elsewhere. "
                    @"Review the updated list.", name];
            }
            return [NSString stringWithFormat:@"Libraries saved. Could not save directories for %@. %@",
                name, Text(api::Error(applied).what())];
        }
    }
    return nil;
}
@end

@interface LocalLibraryTable : NSTableView
- (void)renameSelectedLibrary;
@end

@implementation LocalLibraryTable
- (void)renameSelectedLibrary {
    const NSInteger row = self.selectedRow;
    if (row <= 0) {
        return;
    }
    [self scrollRowToVisible:row];
    NSTableCellView *cell = [self viewAtColumn:1 row:row makeIfNecessary:YES];
    [cell.textField selectText:nil];
}

- (void)mouseDown:(NSEvent *)event {
    const auto point = [self convertPoint:event.locationInWindow fromView:nil];
    const NSInteger row = [self rowAtPoint:point];
    if (event.clickCount == 2 && row > 0 && [self columnAtPoint:point] == 1) {
        [self selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
        [self renameSelectedLibrary];
        return;
    }
    [super mouseDown:event];
}
@end

/* keep path edits in the sheet until Apply, including changes to nonselected rows. */
@interface LocalLibraryEditor : NSPanel <NSTableViewDataSource, NSTableViewDelegate, NSTextFieldDelegate> {
    __weak Browser *browser;
    musik::cube::LibrarySettings draft;
    MusicPaths paths;
    BOOL daemon;
    LocalLibraryTable *libraries;
    NSTableView *pathList;
    NSTextField *message;
    NSString *originalName;
    NSButton *remove, *addPath, *removePath, *apply;
    NSButton *scanOnStartup, *removeMissingFiles;
}
- (instancetype)initWithBrowser:(Browser *)owner selected:(LibraryId)selected daemon:(BOOL)enabled;
@end

@implementation LocalLibraryEditor
- (instancetype)initWithBrowser:(Browser *)owner selected:(LibraryId)selected daemon:(BOOL)enabled {
    self = [super initWithContentRect:NSZeroRect
                            styleMask:NSWindowStyleMaskTitled
                              backing:NSBackingStoreBuffered
                                defer:NO];
    if (!self) {
        return nil;
    }
    self.title = @"Local Libraries";
    self.releasedWhenClosed = NO;
    browser = owner;
    daemon = enabled;
    draft = appkit::SavedLibraries();

    auto action = [&](NSString *key, NSString *title, SEL selector) {
        NSButton *button = [NSButton buttonWithTitle:title target:self action:selector];
        button.identifier = key;
        return button;
    };
    NSButton *add = action(@"new", @"New", @selector(addLibrary:));
    NSButton *open = action(@"open", @"Open…", @selector(chooseLibraryDirectory:));
    remove = action(@"remove", @"Remove…", @selector(removeLibrary:));
    NSStackView *actions = [NSStackView stackViewWithViews:@[ add, open, remove ]];
    libraries = [LocalLibraryTable new];
    appkit::ConfigureLibraryTabList(libraries, @"localLibraries", @"Open library tabs");
    NSScrollView *list = appkit::LibraryListPane(libraries, libraryPaneWidth, visibleRows);

    pathList = [NSTableView new];
    pathList.identifier = @"paths";
    [pathList setAccessibilityLabel:@"Music folders"];
    addPath = action(@"addPath", @"Add Folders…", @selector(choosePaths:));
    removePath = action(@"removePath", @"Remove Folder", @selector(removePath:));
    NSStackView *buttons = [NSStackView stackViewWithViews:@[ addPath, removePath ]];
    NSScrollView *roots = appkit::LibraryListPane(pathList, pathPaneWidth, visibleRows);

    scanOnStartup = [NSButton checkboxWithTitle:@"Scan on startup" target:self action:@selector(changeScanOptions:)];
    scanOnStartup.identifier = @"scanOnStartup";
    removeMissingFiles = [NSButton checkboxWithTitle:@"Remove missing files from the library"
                                              target:self action:@selector(changeScanOptions:)];
    removeMissingFiles.identifier = @"removeMissingFiles";

    NSTextField *heading = [NSTextField labelWithString:self.title];
    heading.font = [NSFont boldSystemFontOfSize:15];
    NSGridView *editor = [NSGridView gridViewWithViews:@[
        @[ heading, NSGridCell.emptyContentView ],
        @[ SettingsLabel(libraries.accessibilityLabel), SettingsLabel(pathList.accessibilityLabel) ],
        @[ list, roots ],
        @[ actions, buttons ],
        @[ scanOnStartup, removeMissingFiles ]
    ]];
    editor.xPlacement = NSGridCellPlacementLeading;
    editor.yPlacement = NSGridCellPlacementCenter;
    editor.rowSpacing = controlSpacing;
    editor.columnSpacing = appkit::panelMargin;
    for (NSView *view in @[ list, roots ]) {
        [editor cellForView:view].xPlacement = NSGridCellPlacementFill;
    }

    NSButton *cancel = action(@"cancel", @"Cancel", @selector(cancelOperation:));
    cancel.keyEquivalent = @"\e";
    apply = action(@"apply", @"Apply", @selector(applyChanges:));
    apply.keyEquivalent = @"\r";
    message = [NSTextField wrappingLabelWithString:@""];
    message.identifier = @"message";
    message.font = [NSFont systemFontOfSize:appkit::secondaryFontSize];
    [apply.widthAnchor constraintGreaterThanOrEqualToConstant:80].active = YES;
    NSStackView *controls = [NSStackView stackViewWithViews:@[ cancel, apply ]];
    message.preferredMaxLayoutWidth = editor.fittingSize.width - controls.fittingSize.width - controlSpacing;
    NSStackView *footer = [NSStackView new];
    [footer addView:message inGravity:NSStackViewGravityLeading];
    [footer addView:controls inGravity:NSStackViewGravityTrailing];
    footer.spacing = controlSpacing;
    footer.alignment = NSLayoutAttributeCenterY;
    NSStackView *body = [NSStackView stackViewWithViews:@[ editor, footer ]];
    [footer.widthAnchor constraintEqualToAnchor:editor.widthAnchor].active = YES;
    body.orientation = NSUserInterfaceLayoutOrientationVertical;
    body.spacing = appkit::panelMargin;
    const auto margin = appkit::panelMargin;
    body.edgeInsets = NSEdgeInsetsMake(margin, margin, margin, margin);
    self.contentView = body;

    for (NSTableView *table in @[ libraries, pathList ]) {
        table.dataSource = self;
        table.delegate = self;
    }
    [libraries reloadData];
    NSInteger row = 0;
    for (size_t i = 0; i < draft.locals.size(); ++i) {
        if (draft.locals[i].id == selected) {
            row = i + 1;
        }
    }
    [self selectLibrary:row];
    self.initialFirstResponder = libraries;
    return self;
}

- (LibraryId)identity {
    return libraries.selectedRow > 0 ? draft.locals[libraries.selectedRow - 1].id : DefaultLocalLibrary;
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)table {
    if (table == libraries) {
        return draft.locals.size() + 1;
    }
    auto found = paths.find([self identity]);
    return found == paths.end() ? 0 : found->second.size();
}

- (NSView *)tableView:(NSTableView *)table viewForTableColumn:(NSTableColumn *)column row:(NSInteger)row {
    NSString *title;
    if (table == libraries) {
        title = row ? Text(draft.locals[row - 1].name) : @"Default local library";
        if ([column.identifier isEqual:appkit::tabCheckboxColumn]) {
            NSButton *box = [NSButton checkboxWithTitle:@"" target:self action:@selector(toggleLibrary:)];
            const auto id = row ? draft.locals[row - 1].id : DefaultLocalLibrary;
            box.state = draft.IsOpen(id);
            box.enabled = row || (!daemon && (!box.state || draft.order.size() > 1));
            box.tag = row;
            [box setAccessibilityLabel:[@"Show tab for " stringByAppendingString:title]];
            return box;
        }
    }
    else {
        title = Text(paths.at([self identity])[row]);
    }
    NSTableCellView *cell = appkit::LibraryLabelCell(title, NSLineBreakByTruncatingMiddle);
    if (table == libraries && row > 0) {
        NSTextField *field = cell.textField;
        field.tag = row;
        field.delegate = self;
        field.editable = YES;
        field.usesSingleLineMode = YES;
        field.placeholderString = @"Library name";
        [field setAccessibilityLabel:@"Library name"];
    }
    return cell;
}

- (void)showMessage:(NSString *)text {
    message.stringValue = text ?: @"";
    message.textColor = NSColor.systemRedColor;
    const auto fit = self.contentView.fittingSize;
    if (!NSEqualSizes(fit, self.contentView.frame.size)) {
        [self setContentSize:fit];
    }
}

- (void)validateNames {
    const NSInteger selected = libraries.selectedRow;
    remove.enabled = selected > 0 && appkit::TrimLibraryField(Text(draft.locals[selected - 1].name)).length;
    NSMutableSet *names = [NSMutableSet setWithObject:@"local"];
    for (const auto &server : draft.remotes) {
        [names addObject:Text(server.Title()).lowercaseString];
    }
    for (const auto &row : draft.locals) {
        NSString *title = appkit::TrimLibraryField(Text(row.name)).lowercaseString;
        if (!title.length || [names containsObject:title]) {
            apply.enabled = NO;
            [self showMessage:title.length ? @"Library names must be unique." : @"Enter a library name."];
            return;
        }
        [names addObject:title];
    }
    apply.enabled = YES;
    NSString *hint = daemon && ![self identity] ? @"The local daemon manages these folders." : nil;
    if (libraries.selectedRow > 0 && pendingOpen(draft.locals[libraries.selectedRow - 1])) {
        hint = @"Apply to open this library in place and load its music folders.";
    }
    [self showMessage:hint];
    message.textColor = NSColor.secondaryLabelColor;
}

- (mc_local_library_options &)scanOptions {
    const auto row = libraries.selectedRow;
    return row > 0 ? draft.locals[row - 1].options : draft.defaultLocal;
}

- (void)changeScanOptions:(id)sender {
    auto &options = [self scanOptions];
    options.scan_on_startup = scanOnStartup.state == NSControlStateValueOn;
    options.remove_missing_files = removeMissingFiles.state == NSControlStateValueOn;
}

- (void)showLibrary {
    NSInteger row = libraries.selectedRow;
    if (row < 0) {
        return;
    }
    const auto identity = [self identity];
    const auto &options = [self scanOptions];
    scanOnStartup.state = options.scan_on_startup;
    removeMissingFiles.state = options.remove_missing_files;
    [self validateNames];
    addPath.enabled = row ? !pendingOpen(draft.locals[row - 1]) : !daemon;
    if (addPath.enabled && !paths.count(identity)) {
        try {
            paths.emplace(identity, [browser pathsForLibrary:identity]);
        }
        catch (const api::Error &error) {
            addPath.enabled = NO;
            [self showMessage:Text(error.what())];
        }
    }
    [pathList reloadData];
    removePath.enabled = pathList.selectedRow >= 0;
}

- (void)selectLibrary:(NSInteger)row {
    [libraries selectRowIndexes:[NSIndexSet indexSetWithIndex:row] byExtendingSelection:NO];
    [libraries scrollRowToVisible:row];
    [self showLibrary];
}

- (void)tableViewSelectionDidChange:(NSNotification *)note {
    if (note.object == libraries) {
        [self showLibrary];
    }
    else {
        removePath.enabled = pathList.selectedRow >= 0;
    }
}

- (void)toggleLibrary:(NSButton *)box {
    /* ending the edit can discard the last row, including its checkbox. */
    [self makeFirstResponder:libraries];
    const NSInteger row = box.tag;
    if (row >= libraries.numberOfRows) {
        return;
    }
    draft.SetOpen(row ? draft.locals[row - 1].id : DefaultLocalLibrary, box.state == NSControlStateValueOn);
    [libraries reloadData];
    [self selectLibrary:row];
}

- (BOOL)performKeyEquivalent:(NSEvent *)event {
    if (!(event.modifierFlags & (NSEventModifierFlagCommand | NSEventModifierFlagControl | NSEventModifierFlagOption))) {
        if (self.firstResponder == libraries && [event.characters isEqual:@"\r"]) {
            [libraries renameSelectedLibrary];
            return YES;
        }
        if ([self.firstResponder isKindOfClass:NSTextView.class] && [event.characters isEqual:@"\e"]) {
            [self.firstResponder doCommandBySelector:@selector(cancelOperation:)];
            return YES;
        }
    }
    return [super performKeyEquivalent:event];
}

- (void)controlTextDidBeginEditing:(NSNotification *)note {
    NSTextField *field = note.object;
    originalName = Text(draft.locals[field.tag - 1].name);
}

- (void)controlTextDidChange:(NSNotification *)note {
    /* keep the editor alive while validating. reloading this row would discard the insertion point. */
    NSTextField *field = note.object;
    draft.locals[field.tag - 1].name = field.stringValue.UTF8String;
    [self validateNames];
}

- (void)controlTextDidEndEditing:(NSNotification *)note {
    NSTextField *field = note.object;
    const NSInteger row = field.tag;
    auto &local = draft.locals[row - 1];
    if (!appkit::TrimLibraryField(field.stringValue).length) {
        NSString *previous = originalName ?: Text(local.name);
        if (local.IsNew() && !previous.length) {
            originalName = nil;
            [self discardLibraryAtRow:row];
            return;
        }
        field.stringValue = previous;
        local.name = previous.UTF8String;
        [self validateNames];
    }
    field.toolTip = field.stringValue;
    NSButton *box = [libraries viewAtColumn:0 row:row makeIfNecessary:NO];
    [box setAccessibilityLabel:[@"Show tab for " stringByAppendingString:field.stringValue]];
    originalName = nil;
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)textView doCommandBySelector:(SEL)command {
    if (command == @selector(cancelOperation:)) {
        if (originalName) {
            control.stringValue = originalName;
            draft.locals[control.tag - 1].name = originalName.UTF8String;
            [self validateNames];
        }
    }
    else if (command == @selector(insertNewline:)) {
        if (!appkit::TrimLibraryField(textView.string).length) {
            return YES;
        }
    }
    else {
        return NO;
    }
    [self makeFirstResponder:libraries];
    return YES;
}

- (void)addLibraryAtURL:(NSURL *)url {
    [self makeFirstResponder:libraries];
    try {
        auto local = url
            ? draft.ExistingLocal(url.lastPathComponent.UTF8String, url.fileSystemRepresentation)
            : draft.NewLocal("");
        if (local.IsNew()) {
            paths.emplace(local.id, Paths {});
        }
        draft.SetOpen(local.id, true);
        draft.locals.push_back(std::move(local));
        [libraries reloadData];
        [self selectLibrary:draft.locals.size()];
        [libraries renameSelectedLibrary];
    }
    catch (const api::Error &error) {
        if (url && error.Result() == MC_ERROR_INVALID_ARGUMENT) {
            [self showMessage:@"This library is already in the list."];
        }
        else {
            [self showMessage:url ? @"Choose a directory containing a readable musik.db." : Text(error.what())];
        }
    }
}

- (void)addLibrary:(id)sender {
    [self addLibraryAtURL:nil];
}

- (void)chooseLibraryDirectory:(id)sender {
    NSOpenPanel *panel = NSOpenPanel.openPanel;
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.message = @"Choose the library directory containing musik.db.";
    [panel beginSheetModalForWindow:self completionHandler:^(NSModalResponse result) {
        if (result == NSModalResponseOK) {
            [self addLibraryAtURL:panel.URL];
        }
    }];
}

- (void)discardLibraryAtRow:(NSInteger)row {
    const auto id = draft.locals[row - 1].id;
    paths.erase(id);
    draft.SetOpen(id, false);
    draft.locals.erase(draft.locals.begin() + row - 1);
    [libraries reloadData];
    [self selectLibrary:row - 1];
}

- (void)removeLibrary:(id)sender {
    [self makeFirstResponder:libraries];
    const NSInteger row = libraries.selectedRow;
    if (row <= 0) {
        return;
    }
    NSAlert *alert = [NSAlert new];
    alert.messageText = [NSString stringWithFormat:@"Remove “%@”?", Text(draft.locals[row - 1].name)];
    alert.informativeText = @"Apply to forget this library. The database and music files will stay on disk.";
    Confirm(self, alert, @"Remove", ^{
        [self discardLibraryAtRow:row];
    });
}

- (void)addPaths:(NSArray<NSURL *> *)urls {
    auto &roots = paths.at([self identity]);
    for (NSURL *url in urls) {
        std::string path(url.fileSystemRepresentation);
        if (std::find(roots.begin(), roots.end(), path) == roots.end()) {
            roots.push_back(std::move(path));
        }
    }
    [pathList reloadData];
    if (!roots.empty()) {
        [pathList selectRowIndexes:[NSIndexSet indexSetWithIndex:roots.size() - 1] byExtendingSelection:NO];
    }
}

- (void)choosePaths:(id)sender {
    NSOpenPanel *panel = NSOpenPanel.openPanel;
    panel.canChooseFiles = NO;
    panel.canChooseDirectories = YES;
    panel.allowsMultipleSelection = YES;
    const auto identity = [self identity];
    [panel beginSheetModalForWindow:self
                  completionHandler:^(NSModalResponse result) {
                      if (result == NSModalResponseOK && identity == [self identity]) {
                          [self addPaths:panel.URLs];
                      }
                  }];
}

- (void)removePath:(id)sender {
    if (pathList.selectedRow < 0 || !addPath.enabled) {
        return;
    }
    auto &roots = paths.at([self identity]);
    roots.erase(roots.begin() + pathList.selectedRow);
    [pathList reloadData];
    removePath.enabled = pathList.selectedRow >= 0;
}

- (void)cancelOperation:(id)sender {
    [self.sheetParent endSheet:self returnCode:NSModalResponseCancel];
}

- (void)applyChanges:(id)sender {
    [self makeFirstResponder:nil];
    [self validateNames];
    if (!apply.enabled) {
        return;
    }
    NSMutableArray *files = [NSMutableArray array];
    for (auto &local : draft.locals) {
        local.name = appkit::TrimLibraryField(Text(local.name)).UTF8String;
        if (pendingOpen(local)) {
            [files addObject:[Text(local.directory) stringByAppendingPathComponent:@"musik.db"]];
        }
    }
    if (!files.count) {
        [self saveChanges];
        return;
    }
    NSAlert *alert = [NSAlert new];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = files.count == 1 ? @"Open this library in place?" : @"Open these libraries in place?";
    alert.informativeText = [NSString stringWithFormat:
        @"musikcube may permanently upgrade the database, preventing older versions from opening it. "
        @"Back up your data before continuing.\n\n%@", [files componentsJoinedByString:@"\n"]];
    Confirm(self, alert, @"Open in Place", ^{
        [self saveChanges];
    });
}

- (void)saveChanges {
    NSString *error = [browser saveLocalLibraries:draft paths:paths];
    if (error) {
        [self showLibrary];
        [self showMessage:error];
        return;
    }
    [self.sheetParent endSheet:self returnCode:NSModalResponseOK];
}
@end

@implementation Browser (LocalLibraries)
- (void)newLocalLibrary:(id)sender {
    [self showLocalLibrary:activeLocal create:YES];
}

- (void)librarySettings:(id)sender {
    const auto selected = [sender isKindOfClass:NSMenuItem.class] && [sender representedObject]
        ? [[sender representedObject] intValue]
        : activeLocal;
    [self showLocalLibrary:selected create:NO];
}

- (void)showLocalLibrary:(LibraryId)selected create:(BOOL)create {
    if (!core || closing || window.attachedSheet) {
        return;
    }
    LocalLibraryEditor *editor = [[LocalLibraryEditor alloc] initWithBrowser:self
                                                                    selected:selected
                                                                      daemon:daemonTab != nil];
#ifdef APPKIT_TEST
    PrepareBackgroundWindow(editor);
#endif
    [window beginSheet:editor completionHandler:nil];
    if (create) {
        [editor addLibrary:nil];
    }
}
@end
