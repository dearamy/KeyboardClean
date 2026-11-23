# KeyboardClean

KeyboardClean pauses input while you wipe your keyboard, trackpad, and mouse. It runs from the Windows system tray or the macOS menu bar.

## Windows

Build on Windows 11 x64 with CMake 3.24 or newer and Visual Studio C++ desktop tools. From the repository root, run:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\windows\build.ps1
```

Open `dist\KeyboardClean.exe` from the desktop you want to clean. Choose **Keyboard Only** (10 minutes) or **Keyboard, Trackpad & Mouse** (60 seconds). Click **Start Cleaning** or press and release **Ctrl+Alt+Shift+K**. Hold the same chord for two seconds to unlock early. The **Unlock Keyboard** button also works in keyboard-only mode. Use the tray icon to reopen or exit KeyboardClean.

Windows system shortcuts such as **Ctrl+Alt+Delete** and secure screens remain available. Input methods that read hardware state and system touchpad gestures can behave differently from ordinary application input.

Use **View Last Cleaning Log** in the main window or tray menu after a session. Each session writes a local JSONL file under `%LOCALAPPDATA%\KeyboardClean\Logs` with lock state changes, visible top-level windows, foreground app changes, and counts of intercepted input by category. The log also counts raw HID media and system-control reports delivered during the lock. These observations can be compared by time with window events. Logs omit window titles and individual key values. Retention is seven days and 10 MB total.

The build runs the session tests through CTest. For desktop integration checks, close KeyboardClean and run `.build\windows\Release\KeyboardCleanDesktopTest.exe dist\KeyboardClean.exe` in the logged-in Windows desktop. The test uses a disposable window and takes roughly 70 seconds, including one full cleaning timer.

The experimental KMDF standard-keyboard filter has a separate build script at `windows\driver\build.ps1`. Pass the matching extracted 26100 Windows Driver Kit root with `-WdkRoot` and select `-Architecture x64` or `-Architecture arm64`. The script produces an unsigned build artifact for driver development. The application currently uses Win32 hooks. The driver release requires HID media filtering, an authenticated desktop-service connection, signing and installation packaging, and physical keyboard validation.

## Build and open on macOS

Use macOS 13 or later and Xcode or Command Line Tools with Swift 6.

```sh
./build.sh
open dist/KeyboardClean.app
```

Keep the app at a consistent location after granting permissions. To preserve access across local builds, set `KEYBOARDCLEAN_SIGN_IDENTITY` to the fingerprint of a local Apple Development identity, or save that fingerprint as one line in `.keyboardclean-signing-identity`. Without an identity, the build uses ad-hoc signing and a rebuild can require granting access again.

## Clean your keyboard

1. Open KeyboardClean and approve the macOS input control request. If no system prompt appears, click **Open Privacy & Security**. The setting name depends on your macOS version, such as **Accessibility** or **Device Control and Data Access**. Click **Check Again** to verify access. If macOS rejects an enabled entry from an older build, remove that entry and add the app shown by **Show App in Finder**. If the app still can’t start the lock, check **Input Monitoring** and reopen KeyboardClean.
2. Choose **Keyboard Only** or **Keyboard, Trackpad & Mouse** in the window or under **Default Cleaning Mode** in the menu bar. Press and release **Control–Option–Command–K** or click **Start Cleaning**. Wait for **Cleaning in Progress** before wiping the keys.
3. Hold **Control–Option–Command–K** for two seconds or let the timer end the session. **Keyboard Only** leaves the pointer active and unlocks after ten minutes. You can also click **Unlock Keyboard**. **Keyboard, Trackpad & Mouse** pauses the built-in trackpad and connected mice and unlocks after 60 seconds. KeyboardClean comes to the front to freeze the cursor and restores input if it loses focus.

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
