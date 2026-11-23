# KeyboardClean

KeyboardClean is a macOS menu bar utility that pauses input so you can wipe your keyboard and trackpad.

## Build and open

Use macOS 13 or later and Xcode or Command Line Tools with Swift 6.

```sh
./build.sh
open dist/KeyboardClean.app
```

Keep the app at a consistent location after granting permissions. To preserve access across local builds, set `KEYBOARDCLEAN_SIGN_IDENTITY` to the fingerprint of a local Apple Development identity, or save that fingerprint as one line in `.keyboardclean-signing-identity`. Without an identity, the build uses ad-hoc signing and a rebuild can require granting access again.

## Clean your keyboard

1. Open KeyboardClean and approve the macOS input control request. If no system prompt appears, click **Open Privacy & Security**. The setting name depends on your macOS version, such as **Accessibility** or **Device Control and Data Access**. Click **Check Again** to verify access. If macOS rejects an enabled entry from an older build, remove that entry and add the app shown by **Show App in Finder**. If the app still can’t start the lock, check **Input Monitoring** and reopen KeyboardClean.
2. Press and release **Control–Option–Command–K** or click **Lock Keyboard & Trackpad**. Wait for **Keyboard & Trackpad Locked** before cleaning. This mode holds the cursor in place and pauses connected mice as well as the trackpad. KeyboardClean comes to the front to freeze the cursor and restores input if it loses focus.
3. Hold **Control–Option–Command–K** for two seconds, or wait for the 60-second timer. Both the keyboard and pointer are restored together.

Turn off **Lock Trackpad and Mouse** in the window or menu to clean the keyboard alone. In that mode, click **Unlock Keyboard**, close the panel, or wait for the ten-minute timer. The hold shortcut works in both modes.

Use **Launch at Login** in the menu to keep the shortcut available after signing in. Use **Quit KeyboardClean** to stop it. During a cleaning session, sleep, screen lock, and user switching end the lock.

Avoid pressing Touch ID or the power button. macOS can still lock the screen or sleep when they are pressed. Caps Lock may still change state. macOS-reserved shortcuts and gestures can vary by Mac and system version. Secure Keyboard Entry can prevent a cleaning session from starting.

Apps that read hardware key state directly can still detect a pressed key. If a voice input app reacts to a single modifier while cleaning, change or turn off that app’s voice shortcut.

KeyboardClean runs offline. It keeps temporary key state in memory to recognize the unlock shortcut and discard remaining events from keys pressed during cleaning.

## Verify

Run `swift test` for the hold gesture, countdown, release logic, and pointer event filtering.

- With Accessibility enabled, start combined mode from a text editor with the shortcut. Verify that typing, trackpad taps, clicks, drags, scrolling, and pinch or swipe gestures do not reach the editor. Check an external mouse as well. Test both the hold shortcut and the 60-second timeout, then verify that normal input resumes.
- Switch to keyboard-only mode. Verify that letters, modifiers, common shortcuts, volume, and brightness behave as expected while cleaning. Click and scroll with the mouse or trackpad, then click **Unlock Keyboard** and verify normal input.
- Try unlocking early, holding for a full two seconds, and pressing a stray key during the hold. Repeat the session and check that no characters leak or restart the lock on release.
- Exercise the menu bar controls and a full-screen app. Check timer expiry, then try locking the screen, putting the Mac to sleep, revoking permissions, and quitting while a session is active.

The design references [OpenKeyboardCleanTool](https://github.com/max1874/open-keyboard-clean-tool) for session event interception, [macOS KeyboardBlocker](https://github.com/huseyinaslim/macos-keyboardblocker) for the menu bar workflow, and [KCleaner](https://github.com/engagetal/KCleaner) for a timed lock and hold-to-unlock gesture.
