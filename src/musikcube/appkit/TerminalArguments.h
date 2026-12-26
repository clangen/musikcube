#pragma once
#import <Foundation/Foundation.h>

/* split the user's arguments before inserting the executable path. quotes group
spaces and backslashes escape characters. no shell evaluates either input. */
inline NSArray<NSString *> *TerminalArguments(NSString *text, NSString *executable) {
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
        [arguments addObject:executable];
    } else {
        arguments[index] = executable;
    }
    return arguments;
}
