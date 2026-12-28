#import "Browser.h"
#include <unistd.h>

namespace {
NSString *const profilesKey = @"Connections";
NSString *const openKey = @"OpenConnectionIDs";
NSString *const selectedKey = @"SelectedConnectionID";
NSString *const orderKey = @"LibraryTabOrder";

NSArray *streamingModes() { return @[ @"Original", @"Unrecognized", @"Always" ]; }
NSArray *encoders() { return @[ @"Mp3", @"Opus", @"Vorbis", @"Flac", @"Aac" ]; }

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
        return [override
            stringByAppendingPathComponent:[name isEqual:@"connections.json"] ? @"server.conf" : name];
    }
    return
        [[configRoot() stringByAppendingPathComponent:@"musikcube/apps"] stringByAppendingPathComponent:name];
}

/* the JSON file and earlier defaults domains used the same prefixed keys. */
void importCarbonKeys(NSDictionary *source, NSMutableDictionary *result) {
    for (NSString *key in @[ @"Appearance", @"ZoomStep", @"Tint", @"LiquidGlass", @"Visualizer",
                             @"DockLayout", profilesKey, orderKey ]) {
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
    NSDictionary *source = command[@"CarbonConnections"] || command[@"CarbonAppearance"] || command[@"ServerHost"]
                               ? command
                               : [defaults persistentDomainForName:@"io.musikcube.carbon"];
    NSMutableDictionary *result = [NSMutableDictionary dictionary];
    importCarbonKeys(source, result);
    for (NSString *key in @[
             @"TabsAtBottom",
             @"PlaybackAtTop",
             @"HideGenres",
             @"SourcesPosition",
             @"CategoryOrder",
             openKey,
             selectedKey,
             @"ServerHost",
             @"ServerPassword",
             @"ServerTLS",
             @"RemotePlayback",
             @"RemoteLibrarySelected",
             @"WebSocketPort",
             @"AudioPort"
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

/* create the replacement with private permissions before writing any passwords. */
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

bool isInteger(id value) {
    return [value isKindOfClass:NSNumber.class] &&
           CFGetTypeID((__bridge CFTypeRef)value) != CFBooleanGetTypeID() &&
           !CFNumberIsFloatType((__bridge CFNumberRef)value);
}

NSString *serverTitle(NSDictionary *server) {
    NSCharacterSet *spaces = NSCharacterSet.whitespaceAndNewlineCharacterSet;
    NSString *name = [server[@"name"] stringByTrimmingCharactersInSet:spaces];
    if (name.length) {
        return name;
    }
    return [server[@"connect_local"] boolValue] ? @"Local server"
                                                : [server[@"host"] stringByTrimmingCharactersInSet:spaces];
}

bool validConnections(NSDictionary *document) {
    if (![document[@"servers"] isKindOfClass:NSArray.class] ||
        ![document[@"tabs"] isKindOfClass:NSArray.class]) {
        return false;
    }
    NSMutableSet *ids = [NSMutableSet setWithObject:@0];
    NSMutableSet *names = [NSMutableSet setWithObject:@"local"];
    for (NSDictionary *server in document[@"servers"]) {
        if (![server isKindOfClass:NSDictionary.class]) {
            return false;
        }
        for (NSString *key in @[ @"id", @"metadata_port", @"audio_port", @"bitrate" ]) {
            if (!isInteger(server[key])) {
                return false;
            }
        }
        for (NSString *key in
             @[ @"tls", @"allow_untrusted", @"connect_local", @"control_playback_on_server" ]) {
            if (!server[key] || CFGetTypeID((__bridge CFTypeRef)server[key]) != CFBooleanGetTypeID()) {
                return false;
            }
        }
        for (NSString *key in @[ @"host", @"name", @"password" ]) {
            if (![server[key] isKindOfClass:NSString.class] || [server[key] containsString:@"\0"]) {
                return false;
            }
        }
        BOOL local = [server[@"connect_local"] boolValue];
        NSString *title = serverTitle(server);
        if ([server[@"name"] rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].location !=
                NSNotFound ||
            [server[@"host"] rangeOfCharacterFromSet:NSCharacterSet.newlineCharacterSet].location !=
                NSNotFound) {
            return false;
        }
        if ([ids containsObject:server[@"id"]] || [server[@"id"] longLongValue] < 1 ||
            [names containsObject:title.lowercaseString] ||
            ![streamingModes() containsObject:server[@"streaming"]] ||
            ![encoders() containsObject:server[@"encoder"]] ||
            ![@[ @64, @96, @128, @196, @256, @320 ] containsObject:server[@"bitrate"]]) {
            return false;
        }
        for (NSString *key in @[ @"metadata_port", @"audio_port" ]) {
            if ([server[key] unsignedLongLongValue] > UINT16_MAX ||
                (!local &&
                 (![[server[@"host"] stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet]
                      length] ||
                  ![server[key] integerValue]))) {
                return false;
            }
        }
        [ids addObject:server[@"id"]];
        [names addObject:title.lowercaseString];
    }
    NSArray *tabs = document[@"tabs"];
    for (id tab in tabs) {
        if (!isInteger(tab)) {
            return false;
        }
    }
    return isInteger(document[@"selected"]) && [tabs containsObject:@0] &&
           [tabs containsObject:document[@"selected"]] && [NSSet setWithArray:tabs].count == tabs.count &&
           [[NSSet setWithArray:tabs] isSubsetOfSet:ids];
}

NSMutableDictionary *values;
NSDictionary *lastConnections;
bool uiFailed, connectionsFailed, uiDirty, connectionsDirty;

NSArray *connectionKeys() { return @[ profilesKey, selectedKey, openKey, orderKey ]; }

void loadConnections(NSDictionary *document) {
    NSMutableArray *profiles = [NSMutableArray array];
    NSMutableDictionary *ids = [@{@0 : @"local"} mutableCopy];
    for (NSDictionary *server in document[@"servers"]) {
        /* only egui can resolve the local daemon from its plugin settings. */
        if ([server[@"connect_local"] boolValue]) {
            continue;
        }
        NSString *key = [server[@"id"] stringValue];
        ids[server[@"id"]] = key;
        [profiles addObject:@{
            @"id" : key,
            @"name" : serverTitle(server),
            @"host" : server[@"host"],
            @"password" : server[@"password"],
            @"ws" : [server[@"metadata_port"] stringValue],
            @"http" : [server[@"audio_port"] stringValue],
            @"tls" : server[@"tls"],
            @"allow_untrusted" : server[@"allow_untrusted"],
            @"playback" : server[@"control_playback_on_server"],
            @"transcode" : @([streamingModes() indexOfObject:server[@"streaming"]]),
            @"format" : @([encoders() indexOfObject:server[@"encoder"]]),
            @"bitrate" : server[@"bitrate"]
        }];
    }
    NSMutableArray *tabs = [NSMutableArray array];
    for (NSNumber *tab in document[@"tabs"]) {
        if (ids[tab]) {
            [tabs addObject:ids[tab]];
        }
    }
    values[profilesKey] = profiles;
    values[orderKey] = [tabs copy];
    [tabs removeObject:@"local"];
    values[openKey] = tabs;
    values[selectedKey] = [document[@"selected"] isEqual:@0] ? nil : ids[document[@"selected"]];
}

NSDictionary *encodeConnections(NSDictionary *previous) {
    NSMutableArray *servers = [NSMutableArray array];
    NSMutableDictionary *ids = [@{@"local" : @0} mutableCopy];
    for (NSDictionary *server in previous[@"servers"]) {
        if ([server[@"connect_local"] boolValue]) {
            [servers addObject:server];
        }
    }
    for (NSDictionary *profile in values[profilesKey]) {
        NSString *key = profile[@"id"];
        /* convert the original AppKit UUIDs once during import. */
        ids[key] = previous ? @(key.longLongValue) : @(servers.count + 1);
        NSUInteger mode = [profile[@"transcode"] unsignedIntegerValue];
        NSUInteger encoder = [profile[@"format"] unsignedIntegerValue];
        if (mode >= streamingModes().count || encoder >= encoders().count) {
            return nil;
        }
        [servers addObject:@{
            @"id" : ids[key],
            @"name" : profile[@"name"] ?: @"",
            @"host" : profile[@"host"] ?: @"",
            @"password" : profile[@"password"] ?: @"",
            @"metadata_port" : @([profile[@"ws"] integerValue]),
            @"audio_port" : @([profile[@"http"] integerValue]),
            @"tls" : @([profile[@"tls"] boolValue]),
            @"allow_untrusted" : @([profile[@"allow_untrusted"] boolValue]),
            @"connect_local" : @NO,
            @"control_playback_on_server" : @([profile[@"playback"] boolValue]),
            @"streaming" : streamingModes()[mode],
            @"encoder" : encoders()[encoder],
            @"bitrate" : profile[@"bitrate"] ?: @128
        }];
    }
    NSMutableOrderedSet *tabs = [NSMutableOrderedSet orderedSet];
    NSArray *open = values[openKey] ?: (values[selectedKey] ? @[ values[selectedKey] ] : @[]);
    for (NSString *key in values[orderKey]) {
        if ([key isEqual:@"local"] || (ids[key] && [open containsObject:key])) {
            [tabs addObject:ids[key]];
        }
    }
    [tabs addObject:@0];
    for (NSDictionary *profile in values[profilesKey]) {
        if ([open containsObject:profile[@"id"]]) {
            [tabs addObject:ids[profile[@"id"]]];
        }
    }
    NSNumber *selected = ids[values[selectedKey] ?: @"local"];
    /* keep egui-only daemon tabs open when editing another connection in AppKit. */
    for (NSDictionary *server in previous[@"servers"]) {
        NSNumber *key = server[@"id"];
        NSUInteger index = [previous[@"tabs"] indexOfObject:key];
        if ([server[@"connect_local"] boolValue] && index != NSNotFound) {
            [tabs insertObject:key atIndex:MIN(index, tabs.count)];
        }
    }
    return @{
        @"servers" : servers,
        @"tabs" : tabs.array,
        @"selected" : [tabs containsObject:selected] ? selected : @0
    };
}

/* on first launch keep AppKit's selection and add other saved connections as closed tabs. */
NSDictionary *mergeProfiles(NSDictionary *appkit, NSDictionary *other) {
    NSMutableDictionary *result = [appkit mutableCopy];
    NSMutableArray *servers = [appkit[@"servers"] mutableCopy];
    for (NSDictionary *server in other[@"servers"]) {
        BOOL duplicate = NO;
        for (NSDictionary *existing in servers) {
            if ([serverTitle(existing) caseInsensitiveCompare:serverTitle(server)] == NSOrderedSame) {
                duplicate = YES;
                break;
            }
        }
        if (!duplicate) {
            NSMutableDictionary *copy = [server mutableCopy];
            copy[@"id"] = @(servers.count + 1);
            [servers addObject:copy];
        }
    }
    result[@"servers"] = servers;
    return result;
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
    lastConnections = readFile(settingsPath(@"connections.json"), connectionsFailed);
    NSDictionary *source = lastConnections;
    if (!source && !connectionsFailed &&
        ![NSProcessInfo.processInfo.environment[@"MUSIKCUBE_GUI_CONFIG"] length]) {
        source = readFile([configRoot() stringByAppendingPathComponent:@"musikcube-egui/server.conf"],
                          connectionsFailed);
    }
    if (source && !validConnections(source)) {
        NSLog(@"Invalid connection settings. Leaving the existing file untouched.");
        connectionsFailed = true;
        source = nil;
    }
    if (!ui && values[profilesKey]) {
        NSDictionary *imported = encodeConnections(nil);
        if (validConnections(imported)) {
            source = mergeProfiles(imported, source);
        } else {
            NSLog(@"Cannot import the saved AppKit connections. Leaving the original preferences untouched.");
        }
    }
    if (source) {
        loadConnections(source);
        if (!connectionsFailed && source != lastConnections &&
            writeFile(settingsPath(@"connections.json"), source)) {
            lastConnections = source;
        }
    }
    if (uiDirty || connectionsDirty) {
        appkit::SavePreferences();
    }
}
} // namespace

namespace appkit {
NSString *NewConnectionID() {
    Preferences();
    static unsigned long long next = 1;
    for (NSDictionary *server in lastConnections[@"servers"]) {
        next = std::max(next, [server[@"id"] unsignedLongLongValue] + 1);
    }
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
    bool pending = uiDirty || connectionsDirty;
    if ([connectionKeys() containsObject:key]) {
        connectionsDirty = true;
    } else {
        uiDirty = true;
    }
    if (!pending) {
        dispatch_async(dispatch_get_main_queue(), ^{
            SavePreferences();
        });
    }
}

void SavePreferences() {
    if (connectionsDirty && !connectionsFailed) {
        NSDictionary *document = encodeConnections(lastConnections ?: @{});
        NSString *path = settingsPath(@"connections.json");
        NSDictionary *current = readFile(path, connectionsFailed);
        if (connectionsFailed || !validConnections(document) ||
            (current != lastConnections && ![current isEqual:lastConnections])) {
            NSLog(@"Invalid or externally modified connections. Leaving %@ untouched.", path);
            connectionsFailed = true;
        } else if (writeFile(path, document)) {
            lastConnections = document;
        }
    }
    if (uiDirty && !uiFailed) {
        NSMutableDictionary *ui = [values mutableCopy];
        [ui removeObjectsForKeys:connectionKeys()];
        [ui removeObjectsForKeys:@[
            @"ServerHost", @"ServerPassword", @"ServerTLS", @"RemotePlayback", @"RemoteLibrarySelected",
            @"WebSocketPort", @"AudioPort"
        ]];
        writeFile(settingsPath(@"appkit.json"), ui);
    }
    uiDirty = connectionsDirty = false;
}
} // namespace appkit
