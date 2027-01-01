#import "Browser.h"
#include <unistd.h>

namespace {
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
        [[configRoot() stringByAppendingPathComponent:@"musikcube"] stringByAppendingPathComponent:name];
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
and never seed an isolated test from the user's normal login. */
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
musik::cube::LibrarySettings saved;
bool uiFailed, librariesFailed, uiDirty, saveScheduled;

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
    /* keep credentials and desktop tab state out of the UI preferences. */
    [values removeObjectsForKeys:@[ @"Connections", @"SelectedConnectionID", @"OpenConnectionIDs", @"LibraryTabOrder" ]];
    try {
        saved = musik::cube::LibrarySettings::Read();
    } catch (const api::Error &) {
        NSLog(@"Could not read libraries. Leaving the existing file untouched.");
        librariesFailed = true;
    }
    if (uiDirty) {
        appkit::SavePreferences();
    }
}
} // namespace

namespace appkit {
musik::cube::SavedRemoteLibrary RemoteLibraryFromFields(NSDictionary *fields) {
    musik::cube::SavedRemoteLibrary server;
    server.id = [fields[appkit::remoteKey::identifier] intValue];
    server.name = [fields[appkit::remoteKey::name] UTF8String] ?: "";
    server.host = [fields[appkit::remoteKey::host] UTF8String] ?: "";
    server.password = [fields[appkit::remoteKey::password] UTF8String] ?: "";
    server.websocketPort = [fields[appkit::remoteKey::websocketPort] intValue];
    server.httpPort = [fields[appkit::remoteKey::httpPort] intValue];
    server.tls = [fields[appkit::remoteKey::tls] boolValue];
    server.allowUntrusted = [fields[appkit::remoteKey::allowUntrusted] boolValue];
    server.controlPlayback = [fields[appkit::remoteKey::controlPlayback] boolValue];
    server.transcodeMode = static_cast<mc_remote_transcode_mode>([fields[appkit::remoteKey::transcode] unsignedIntValue]);
    server.encoder = static_cast<mc_remote_transcoder_format>([fields[appkit::remoteKey::format] unsignedIntValue]);
    server.bitrate = [fields[appkit::remoteKey::bitrate] unsignedIntValue] ?: 128;
    return server;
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
    uiDirty = true;
    if (!saveScheduled) {
        saveScheduled = true;
        dispatch_async(dispatch_get_main_queue(), ^{
            SavePreferences();
        });
    }
}

const musik::cube::LibrarySettings &SavedLibraries() {
    Preferences();
    return saved;
}

NSString *LocalLibraryName(musik::cube::LibraryId identity) {
    for (const auto &local : SavedLibraries().locals) {
        if (local.id == identity) {
            return Text(local.name);
        }
    }
    return @"Local";
}

NSArray<NSDictionary *> *RemoteConnections() {
    NSMutableArray *remotes = [NSMutableArray array];
    for (const auto &server : SavedLibraries().remotes) {
        if (server.connectLocal) {
            continue;
        }
        NSString *key = @(server.id).stringValue;
        [remotes addObject:@{
            appkit::remoteKey::identifier : key,
            appkit::remoteKey::name : Text(server.name),
            appkit::remoteKey::host : Text(server.host),
            appkit::remoteKey::password : Text(server.password),
            appkit::remoteKey::websocketPort : @(server.websocketPort).stringValue,
            appkit::remoteKey::httpPort : @(server.httpPort).stringValue,
            appkit::remoteKey::tls : @(server.tls),
            appkit::remoteKey::allowUntrusted : @(server.allowUntrusted),
            appkit::remoteKey::controlPlayback : @(server.controlPlayback),
            appkit::remoteKey::transcode : @(static_cast<unsigned>(server.transcodeMode)),
            appkit::remoteKey::format : @(static_cast<unsigned>(server.encoder)),
            appkit::remoteKey::bitrate : @(server.bitrate)
        }];
    }
    return remotes;
}

NSArray<NSString *> *OpenRemoteIDs() {
    NSMutableArray *open = [NSMutableArray array];
    const auto &libraries = SavedLibraries();
    for (const auto &server : libraries.remotes) {
        if (!server.connectLocal && libraries.IsOpen(server.id)) {
            [open addObject:@(server.id).stringValue];
        }
    }
    return open;
}

mc_result SelectLibrary(musik::cube::LibraryId id) {
    return librariesFailed ? MC_ERROR_IO : saved.Select(id);
}

mc_result SaveLibraries(musik::cube::LibrarySettings &draft) {
    if (librariesFailed) {
        return MC_ERROR_IO;
    }
    const auto result = draft.Save();
    if (result == MC_OK) {
        saved = draft;
    }
    return result;
}

mc_result SaveConnections(NSArray<NSDictionary *> *remotes, NSArray<NSString *> *open) {
    auto draft = SavedLibraries();
    /* leave daemon entries managed by other clients in their original tab positions. */
    auto &servers = draft.remotes;
    servers.erase(std::remove_if(servers.begin(), servers.end(), [](const auto &row) {
        return !row.connectLocal;
    }), servers.end());
    for (NSDictionary *fields in remotes) {
        auto server = RemoteLibraryFromFields(fields);
        if ([open containsObject:fields[remoteKey::identifier]]) {
            draft.SetOpen(server.id, true);
        }
        servers.push_back(std::move(server));
    }
    for (const auto &server : saved.remotes) {
        if (!server.connectLocal && ![open containsObject:@(server.id).stringValue]) {
            draft.SetOpen(server.id, false);
        }
    }
    return SaveLibraries(draft);
}

void SavePreferences() {
    saveScheduled = false;
    if (uiDirty && !uiFailed) {
        writeFile(settingsPath(@"appkit.json"), values);
    }
    uiDirty = false;
}
} // namespace appkit
