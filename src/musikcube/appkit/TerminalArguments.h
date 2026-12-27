#pragma once
#import <Foundation/Foundation.h>

/* split the user's arguments before inserting the player command. quotes group
spaces and backslashes escape characters. no shell evaluates either input. */
inline NSArray<NSString *> *TerminalArguments(NSString *text, NSArray<NSString *> *player) {
    NSMutableArray *arguments = [NSMutableArray array];
    NSMutableString *word = nil;
    unichar quote = 0;
    for (NSUInteger i = 0; i < text.length; ++i) {
        unichar c = [text characterAtIndex:i];
        if (!quote && [NSCharacterSet.whitespaceAndNewlineCharacterSet characterIsMember:c]) {
            if (word) {
                [arguments addObject:word];
                word = nil;
            }
            continue;
        }
        if (!word) {
            word = [NSMutableString string];
        }
        if (c == quote && quote) {
            quote = 0;
        } else if (!quote && (c == '"' || c == '\'')) {
            quote = c;
        } else {
            if (c == '\\' && quote != '\'') {
                if (++i == text.length) {
                    return nil;
                }
                c = [text characterAtIndex:i];
            }
            [word appendString:[NSString stringWithCharacters:&c length:1]];
        }
    }
    if (quote) {
        return nil;
    }
    if (word) {
        [arguments addObject:word];
    }

    NSUInteger index = [arguments indexOfObject:@"{musikcube}"];
    if (index == NSNotFound) {
        [arguments addObjectsFromArray:player];
    } else {
        [arguments replaceObjectsInRange:NSMakeRange(index, 1) withObjectsFromArray:player];
    }
    return arguments;
}

inline NSURL *WriteTerminalCommand(NSArray<NSString *> *player, NSError **error) {
    NSMutableString *script = [NSMutableString stringWithString:@"#!/bin/sh\nexec"];
    for (NSString *arg in player) {
        [script appendFormat:@" '%@'", [arg stringByReplacingOccurrencesOfString:@"'" withString:@"'\\''"]];
    }
    [script appendString:@"\n"];

    NSFileManager *files = NSFileManager.defaultManager;
    NSString *name = [NSString stringWithFormat:@"musikcube-%@.command", NSUUID.UUID.UUIDString];
    NSURL *url = [files.temporaryDirectory URLByAppendingPathComponent:name];
    NSData *data = [script dataUsingEncoding:NSUTF8StringEncoding];
    if (![data writeToURL:url options:NSDataWritingWithoutOverwriting error:error]) {
        return nil;
    }
    if (![files setAttributes:@{ NSFilePosixPermissions: @0700 } ofItemAtPath:url.path error:error]) {
        [files removeItemAtURL:url error:nil];
        return nil;
    }
    return url;
}
