#import "Browser.h"
#include <unistd.h>

namespace {
NSString *const profilesKey = @"Connections";
NSString *const openKey = @"OpenConnectionIDs";
NSString *const selectedKey = @"SelectedConnectionID";
NSString *const orderKey = @"LibraryTabOrder";

NSString *configRoot() {
    NSDictionary *env = NSProcessInfo.processInfo.environment;
    NSString *root = env[@"XDG_CONFIG_HOME"];
    if (root.length) {
        return root;
    }
    return [(env[@"HOME"] ?: NSHomeDirectory()) stringByAppendingPathComponent:@".config"];
}

NSString *settingsPath(NSString *name) {
    NSString *override = NSProcessInfo.processInfo.environment[@"MUSIKCUBE_GUI_CONFIG"];
    if (override.length) {
        return [override stringByAppendingPathComponent:name];
    }
    return
        [[configRoot() stringByAppendingPathComponent:@"musikcube/apps"] stringByAppendingPathComponent:name];
}

/* the JSON file and earlier defaults domains used the same prefixed keys. */
void importCarbonKeys(NSDictionary *source, NSMutableDictionary *result) {
    for (NSString *key in @[ @"Appearance", @"ZoomStep", @"Tint", @"LiquidGlass", @"Visualizer",
                             @"DockLayout" ]) {
        NSString *oldKey = [@"Carbon" stringByAppendingString:key];
        if (source[oldKey]) {
            result[key] = source[oldKey];
            [result removeObjectForKey:oldKey];
        }
    }
}

/* the old app and command had separate defaults domains. import only AppKit's keys, once,
and never seed an isolated profile from the user's normal login. */
NSDictionary *legacyPreferences() {
    NSDictionary *env = NSProcessInfo.processInfo.environment;
    if ([env[@"MUSIKCUBE_GUI_CONFIG"] length] || [env[@"XDG_CONFIG_HOME"] length]) {
        return @{};
    }
    NSUserDefaults *defaults = NSUserDefaults.standardUserDefaults;
    NSDictionary *command = [defaults persistentDomainForName:@"musikcube-carbon"];
    NSDictionary *source = command[@"CarbonAppearance"]
                               ? command
                               : [defaults persistentDomainForName:@"io.musikcube.carbon"];
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    importCarbonKeys(source, result);
    for (NSString *key in @[
             @"TabsAtBottom",
             @"PlaybackAtTop",
             @"HideGenres",
             @"SourcesPosition",
             @"CategoryOrder"
         ]) {
        result[key] = source[key];
    }
    result[@"WindowFrame"] = source[@"NSWindow Frame CarbonLibraryWindow"];
    NSData *columns = source[@"NSTableView Columns v3 CarbonTracks"];
    if ([columns isKindOfClass:NSData.class]) {
        NSSet *types =
            [NSSet setWithArray:@[ NSArray.class, NSDictionary.class, NSString.class, NSNumber.class ]];
        NSKeyedUnarchiver *reader = [[NSKeyedUnarchiver alloc] initForReadingFromData:columns error:nil];
        reader.decodingFailurePolicy = NSDecodingFailurePolicySetErrorAndReturn;
        result[@"TrackColumns"] = [reader decodeObjectOfClasses:types forKey:@"Array"];
        [reader finishDecoding];
    }
    return result;
}

/* create the replacement with private permissions before writing the UI preferences. */
bool writeFile(NSString *path, NSDictionary *data) {
    NSError *error = nil;
    NSData *json = [NSJSONSerialization dataWithJSONObject:data
                                                   options:NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys
                                                     error:&error];
    if (!json || ![NSFileManager.defaultManager createDirectoryAtPath:path.stringByDeletingLastPathComponent
                                          withIntermediateDirectories:YES
                                                           attributes:@{
                                                               NSFilePosixPermissions : @0700
                                                           }
                                                                error:&error]) {
        NSLog(@"Cannot save %@: %@", path, error.localizedDescription);
        return false;
    }
    std::string temp(path.fileSystemRepresentation);
    temp += ".XXXXXX";
    int file = mkstemp(temp.data());
    if (file < 0) {
        NSLog(@"Cannot create temporary file for %@: %s", path, strerror(errno));
        return false;
    }
    NSUInteger offset = 0;
    while (offset < json.length) {
        ssize_t count = write(file, (const char *)json.bytes + offset, json.length - offset);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            break;
        }
        offset += count;
    }
    if (close(file) || offset != json.length || rename(temp.c_str(), path.fileSystemRepresentation)) {
        NSLog(@"Cannot save %@: %s", path, strerror(errno));
        unlink(temp.c_str());
        return false;
    }
    return true;
}

NSDictionary *readFile(NSString *path, bool &failed) {
    NSError *error = nil;
    NSData *data = [NSData dataWithContentsOfFile:path options:0 error:&error];
    if (!data && error.code == NSFileReadNoSuchFileError) {
        return nil;
    }
    id value = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:&error] : nil;
    if (![value isKindOfClass:NSDictionary.class]) {
        NSLog(@"Cannot load %@. Leaving the existing file untouched.", path);
        failed = true;
        return nil;
    }
    return value;
}

bool validUI(NSDictionary *ui) {
    for (NSString *key in @[ @"Appearance", @"DockLayout", @"Visualizer", @"WindowFrame" ]) {
        if (ui[key] && ![ui[key] isKindOfClass:NSString.class]) {
            return false;
        }
    }
    for (NSString *key in @[
             @"ZoomStep", @"LiquidGlass", @"FlipTransportControls", @"PeakMeterColors",
             appkit::closeToMenuBarKey, @"HideGenres", @"TabsAtBottom", @"PlaybackAtTop", @"SourcesPosition"
         ]) {
        if (ui[key] && ![ui[key] isKindOfClass:NSNumber.class]) {
            return false;
        }
    }
    for (NSString *key in @[ @"TrackColumns", @"CategoryOrder", @"Tint" ]) {
        if (ui[key] && ![ui[key] isKindOfClass:NSArray.class]) {
            return false;
        }
    }
    for (id value in ui[@"Tint"]) {
        if (![value isKindOfClass:NSNumber.class]) {
            return false;
        }
    }
    for (NSDictionary *column in ui[@"TrackColumns"]) {
        if (![column isKindOfClass:NSDictionary.class] ||
            ![column[@"Identifier"] isKindOfClass:NSString.class] ||
            ![column[@"Width"] isKindOfClass:NSNumber.class]) {
            return false;
        }
    }
    return true;
}

NSMutableDictionary *values;
musik::cube::RemoteLibrarySettings saved;
bool uiFailed, connectionsFailed, uiDirty, connectionsDirty, saveScheduled;

NSArray *connectionKeys() { return @[ profilesKey, selectedKey, openKey, orderKey ]; }

void loadConnections() {
    saved = musik::cube::RemoteLibrarySettings::Read();
    NSMutableArray *profiles = [NSMutableArray array];
    NSMutableArray *open = [NSMutableArray array];
    NSMutableArray *order = [NSMutableArray array];
    for (const auto &server : saved.profiles) {
        NSString *key = @(server.id).stringValue;
        [profiles addObject:@{
            @"id" : key,
            @"name" : Text(server.name),
            @"host" : Text(server.host),
            @"password" : Text(server.password),
            @"ws" : @(server.websocketPort).stringValue,
            @"http" : @(server.httpPort).stringValue,
            @"tls" : @(server.tls),
            @"allow_untrusted" : @(server.allowUntrusted),
            @"playback" : @(server.controlPlayback),
            @"transcode" : @(static_cast<unsigned>(server.transcodeMode)),
            @"format" : @(static_cast<unsigned>(server.encoder)),
            @"bitrate" : @(server.bitrate)
        }];
        if (server.showTab) {
            [open addObject:key];
        }
    }
    for (auto tab : saved.order) {
        [order addObject:tab ? @(tab).stringValue : @"local"];
    }
    values[profilesKey] = profiles;
    values[orderKey] = order;
    values[openKey] = open;
    const auto selected = saved.VisibleSelection();
    values[selectedKey] = selected ? @(selected).stringValue : nil;
}

void loadPreferences() {
    NSString *path = settingsPath(@"appkit.json");
    NSDictionary *ui = readFile(path, uiFailed);
    bool importing = !ui && !uiFailed;
    if (importing) {
        path = settingsPath(@"carbon.json");
        NSDictionary *previous = readFile(path, uiFailed);
        if (previous) {
            NSMutableDictionary *converted = [previous mutableCopy];
            importCarbonKeys(previous, converted);
            ui = converted;
        }
    }
    if (ui && !validUI(ui)) {
        NSLog(@"Invalid AppKit settings. Leaving %@ untouched.", path);
        uiFailed = true;
        ui = nil;
    }
    values = [(ui ?: (uiFailed ? @{} : legacyPreferences())) mutableCopy];
    uiDirty = importing && !uiFailed && (ui || values.count);
    [values removeObjectsForKeys:connectionKeys()];
    try {
        loadConnections();
    } catch (const api::Error &) {
        NSLog(@"Could not read remote libraries. Leaving the existing file untouched.");
        connectionsFailed = true;
    }
    if (uiDirty || connectionsDirty) {
        appkit::SavePreferences();
    }
}
} // namespace

namespace appkit {
musik::cube::SavedRemoteLibrary ServerProfileFromFields(NSDictionary *fields) {
    musik::cube::SavedRemoteLibrary server;
    server.id = [fields[@"id"] intValue];
    server.name = [fields[@"name"] UTF8String] ?: "";
    server.host = [fields[@"host"] UTF8String] ?: "";
    server.password = [fields[@"password"] UTF8String] ?: "";
    server.websocketPort = [fields[@"ws"] intValue];
    server.httpPort = [fields[@"http"] intValue];
    server.tls = [fields[@"tls"] boolValue];
    server.allowUntrusted = [fields[@"allow_untrusted"] boolValue];
    server.controlPlayback = [fields[@"playback"] boolValue];
    server.transcodeMode = static_cast<mc_remote_transcode_mode>([fields[@"transcode"] unsignedIntValue]);
    server.encoder = static_cast<mc_remote_transcoder_format>([fields[@"format"] unsignedIntValue]);
    server.bitrate = [fields[@"bitrate"] unsignedIntValue] ?: 128;
    return server;
}

NSString *NewConnectionID() {
    Preferences();
    static auto next = saved.NextId();
    return @(next++).stringValue;
}

NSDictionary *Preferences() {
    if (!values) {
        loadPreferences();
    }
    return values;
}

void SetPreference(NSString *key, id value) {
    id old = Preferences()[key];
    if (old == value || [old isEqual:value]) {
        return;
    }
    values[key] = [value copy];
    if ([connectionKeys() containsObject:key]) {
        connectionsDirty = true;
    } else {
        uiDirty = true;
    }
    if (!saveScheduled) {
        saveScheduled = true;
        dispatch_async(dispatch_get_main_queue(), ^{
            SavePreferences();
        });
    }
}

mc_result SaveConnections(NSArray<NSDictionary *> *profiles, NSArray<NSString *> *open) {
    if (connectionsFailed) {
        return MC_ERROR_IO;
    }
    auto draft = saved;
    draft.profiles.clear();
    draft.order.clear();
    for (NSDictionary *fields in profiles) {
        auto server = ServerProfileFromFields(fields);
        server.showTab = [open containsObject:fields[@"id"]];
        draft.profiles.push_back(std::move(server));
    }
    for (NSString *key in values[orderKey]) {
        draft.order.push_back(key.intValue);
    }
    const auto selected = [values[selectedKey] intValue];
    if (selected != saved.VisibleSelection()) {
        draft.selected = selected;
    }
    const auto result = draft.Save();
    if (result == MC_OK) {
        saved = std::move(draft);
        values[profilesKey] = [profiles copy];
        values[openKey] = [open copy];
        const auto active = saved.VisibleSelection();
        values[selectedKey] = active ? @(active).stringValue : nil;
        connectionsDirty = false;
    }
    return result;
}

void SavePreferences() {
    saveScheduled = false;
    if (connectionsDirty && SaveConnections(values[profilesKey], values[openKey]) != MC_OK) {
        [(Browser *)NSApp.delegate presentError:@"Could not save remote libraries. Changes are unsaved."];
    }
    if (uiDirty && !uiFailed) {
        NSMutableDictionary *ui = [values mutableCopy];
        [ui removeObjectsForKeys:connectionKeys()];
        writeFile(settingsPath(@"appkit.json"), ui);
    }
    uiDirty = false;
}
} // namespace appkit
