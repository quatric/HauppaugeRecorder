/* The "Picture Position" menu of the Mac apps; see picshift.h. */
#import <Cocoa/Cocoa.h>
#include "picshift.h"

#ifndef __has_feature
#define __has_feature(x) 0 /* GCC, for PowerPC */
#endif

/* Adds the submenu; the items send nudgePicture: to target with their direction as the tag. */
static inline void picshift_add_menu(NSMenu *parent, id target)
{
    static const unichar keys[5] = {'0', NSUpArrowFunctionKey, NSDownArrowFunctionKey, NSLeftArrowFunctionKey,
                                    NSRightArrowFunctionKey};
    NSString *titles[5] = {@"Center Picture", @"Move Up", @"Move Down", @"Move Left", @"Move Right"};
    static const int order[5] = {PICSHIFT_UP, PICSHIFT_DOWN, PICSHIFT_LEFT, PICSHIFT_RIGHT, PICSHIFT_CENTRE};
    NSMenu *sub = [[NSMenu alloc] initWithTitle:@"Picture Position"];
    int i;
    for (i = 0; i < 5; i++) {
        const int d = order[i];
        NSMenuItem *it = [sub addItemWithTitle:titles[d]
                                        action:@selector(nudgePicture:)
                                 keyEquivalent:[NSString stringWithCharacters:&keys[d] length:1]];
        [it setKeyEquivalentModifierMask:(1u << 20) | (1u << 19)]; /* Command + Option */
        [it setTag:d];
        [it setTarget:target];
    }
    NSMenuItem *head = [parent addItemWithTitle:@"Picture Position" action:NULL keyEquivalent:@""];
    [head setSubmenu:sub];
#if !__has_feature(objc_arc)
    [sub release];
#endif
}

static inline void picshift_load(int *x, int *y)
{
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    *x = picshift_clamp((int)[ud integerForKey:@"shiftX"]);
    *y = picshift_clamp((int)[ud integerForKey:@"shiftY"]);
}

/* for nudgePicture: */
static inline void picshift_menu_move(id sender, int *x, int *y)
{
    picshift_nudge((int)[sender tag], x, y);
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    [ud setInteger:*x forKey:@"shiftX"];
    [ud setInteger:*y forKey:@"shiftY"];
}
