#pragma once
#import <AppKit/AppKit.h>

static NSString *const preferredInterfaceKey = @"PreferredInterface";

inline NSString *AutomaticInterfaceForLaunch(NSUserDefaults *defaults, NSEventModifierFlags modifiers) {
    if (modifiers & NSEventModifierFlagOption) {
        /* the user may close the chooser without launching either player. */
        [defaults removeObjectForKey:preferredInterfaceKey];
        return nil;
    }
    return [defaults stringForKey:preferredInterfaceKey];
}
