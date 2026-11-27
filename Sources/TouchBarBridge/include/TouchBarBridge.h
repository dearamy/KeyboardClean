#import <AppKit/AppKit.h>
#include <stdbool.h>

NS_ASSUME_NONNULL_BEGIN

bool KCHasTouchBar(void);
bool KCPresentTouchBarLock(NSTouchBar *bar);
bool KCDismissTouchBarLock(NSTouchBar *bar);

NS_ASSUME_NONNULL_END
