# KeyboardClean

KeyboardClean is a macOS menu bar utility that pauses keyboard input so you can wipe your keys. The mouse and trackpad stay active.

## Build and open

Use macOS 13 or later and Xcode or Command Line Tools with Swift 6.

```sh
./build.sh
open dist/KeyboardClean.app
```

The build is signed for local use. Keep the app at a consistent location after granting permissions. If a rebuild resets access, remove and re-add KeyboardClean in System Settings.

## Clean your keyboard

1. Open the keyboard icon in the menu bar. On first use, allow KeyboardClean under **System Settings › Privacy & Security › Accessibility**, then click **Check Again**. If macOS still rejects the lock, check **Input Monitoring** and reopen the app.
2. Press and release **Control–Option–Command–K** or click **Lock Keyboard**. Wait for **Keyboard Locked** before cleaning.
3. Click **Unlock Keyboard**, hold **Control–Option–Command–K** for two seconds, or wait for the ten-minute timer. Closing the cleaning window ends the session too.

Use **Launch at Login** in the menu to keep the shortcut available after signing in. Use **Quit KeyboardClean** to stop it. During a cleaning session, sleep, screen lock, and user switching end the lock.

Touch ID and the power button are handled by the hardware. Caps Lock may still change state. System-reserved shortcuts and the behavior of some function and media keys can vary by Mac and macOS version. Secure Keyboard Entry can prevent a cleaning session from starting.

KeyboardClean runs offline. It keeps temporary key state in memory to recognize the unlock shortcut and discard remaining events from keys pressed during cleaning.

## Verify

Run `swift test` for the hold gesture, countdown, and release logic.

- With Accessibility enabled, start from a text editor with the shortcut and verify that letters, modifiers, common shortcuts, volume, and brightness behave as expected while cleaning. Click and scroll with the mouse or trackpad, then click **Unlock Keyboard** and verify normal input.
- Try unlocking early, holding for a full two seconds, and pressing a stray key during the hold. Repeat the session and check that no characters leak or restart the lock on release.
- Exercise the menu bar controls and a full-screen app. Check timer expiry, then try locking the screen, putting the Mac to sleep, revoking permissions, and quitting while a session is active.

The design references [OpenKeyboardCleanTool](https://github.com/max1874/open-keyboard-clean-tool) for session event interception, [macOS KeyboardBlocker](https://github.com/huseyinaslim/macos-keyboardblocker) for the menu bar workflow, and [KCleaner](https://github.com/engagetal/KCleaner) for a timed lock and hold-to-unlock gesture.
