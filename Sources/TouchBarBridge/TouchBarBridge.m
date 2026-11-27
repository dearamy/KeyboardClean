#import "TouchBarBridge.h"
#include <dlfcn.h>

// Private entry points are checked before use so the rest of cleaning can
// continue on macOS versions that don't provide the system-modal bar.
@interface NSTouchBar (KeyboardCleanSystemModal)
+ (void)presentSystemModalTouchBar:(NSTouchBar *)bar
                         placement:(long long)placement
          systemTrayItemIdentifier:(nullable NSTouchBarItemIdentifier)identifier;
+ (void)dismissSystemModalTouchBar:(NSTouchBar *)bar;
@end

static void *DFRFunction(const char *name) {
    // These functions are used on the main thread. Keep the framework loaded
    // for as long as the application can present a Touch Bar.
    static void *framework;
    static BOOL opened;
    if (!opened) {
        opened = YES;
        framework = dlopen("/System/Library/PrivateFrameworks/DFRFoundation.framework/DFRFoundation",
                           RTLD_LAZY | RTLD_LOCAL);
    }
    return framework ? dlsym(framework, name) : NULL;
}

bool KCHasTouchBar(void) {
    CGSize (*screenSize)(void) = (CGSize (*)(void))DFRFunction("DFRGetScreenSize");
    if (!screenSize) return false;
    CGSize size = screenSize();
    return size.width > 0 && size.height > 0;
}

bool KCPresentTouchBarLock(NSTouchBar *bar) {
    if (![NSTouchBar respondsToSelector:@selector(presentSystemModalTouchBar:placement:systemTrayItemIdentifier:)] ||
        ![NSTouchBar respondsToSelector:@selector(dismissSystemModalTouchBar:)]) {
        return false;
    }

    void (*showsCloseBox)(BOOL) = (void (*)(BOOL))DFRFunction("DFRSystemModalShowsCloseBoxWhenFrontMost");
    if (!showsCloseBox) return false;

    @try {
        showsCloseBox(NO);
        // Full-width placement takes over the Control Strip too.
        [NSTouchBar presentSystemModalTouchBar:bar placement:1 systemTrayItemIdentifier:nil];
        return true;
    } @catch (NSException *exception) {
        NSLog(@"KeyboardClean couldn't present the Touch Bar lock (%@).", exception.name);
        KCDismissTouchBarLock(bar);
        return false;
    }
}

bool KCDismissTouchBarLock(NSTouchBar *bar) {
    if (![NSTouchBar respondsToSelector:@selector(dismissSystemModalTouchBar:)]) return false;
    @try {
        [NSTouchBar dismissSystemModalTouchBar:bar];
        return true;
    } @catch (NSException *exception) {
        NSLog(@"KeyboardClean couldn't dismiss the Touch Bar lock (%@).", exception.name);
        return false;
    }
}
