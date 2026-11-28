# KeyboardClean

KeyboardClean pauses input while you wipe your keyboard, trackpad, and mouse. It runs from the macOS menu bar or the Windows system tray.

## Download

Download the latest release from [GitHub Releases](https://github.com/dearamy/KeyboardClean/releases/latest):

- **macOS (Apple Silicon & Intel, macOS 13+)**: `KeyboardClean-<version>-macOS.dmg` — signed with Developer ID and notarized by Apple. Open the `.dmg`, drag **KeyboardClean** to **Applications**, and launch it.
- **Windows (Windows 11 x64)**: `KeyboardClean-<version>-Windows-x64.zip` — extract and run `KeyboardClean.exe`.

## macOS

### Clean your keyboard

KeyboardClean uses native macOS Liquid Glass (`NSGlassEffectView` and SwiftUI Liquid Glass on macOS 26+, with native vibrancy on macOS 13–15). While idle, it behaves like a normal desktop window; during a cleaning session, it promotes to a floating HUD with a smooth continuous countdown ring and monospaced rolling digits.

1. Open KeyboardClean and approve the macOS input control request. If no system prompt appears, click **Open Privacy & Security**. The setting name depends on your macOS version, such as **Accessibility** or **Device Control and Data Access**. Click **Check Again** to verify access. If macOS rejects an enabled entry from an older build, remove that entry and add the app shown by **Show App in Finder**. If the app still can’t start the lock, check **Input Monitoring** and reopen KeyboardClean.
2. Open **Settings** (gear icon or **Settings…** in the menu bar) to customize:
   - **What to Lock**: **Keyboard** (also locks the Touch Bar on supported Macs) and **Trackpad & Mouse** (at least one must stay enabled).
   - **Lock & Unlock Shortcut**: record any shortcut using **⌘** + at least one other modifier + a letter, number, or Space (default **Control–Option–Command–K**), or reset to default.
   - **Launch at Login**: register or manage startup via macOS Login Items.
3. Press and release your lock shortcut or click **Start Cleaning**. Wait for **Cleaning in Progress** before wiping.
4. Hold your lock shortcut for two seconds or let the timer end the session. When only **Keyboard** is locked, the pointer stays active, auto-unlocks after 10 minutes, and you can also click **End Cleaning**. When **Trackpad & Mouse** is locked, cleaning auto-unlocks after 60 seconds (when both Keyboard and Trackpad & Mouse are locked, KeyboardClean comes to the front to freeze the cursor and restores input if it loses focus).

On Macs with a supported Touch Bar, locking **Keyboard** replaces its controls with **Touch Bar Locked** for the duration of the session. Wait for that label on the Touch Bar before wiping it. This uses an undocumented macOS interface, so availability can vary by macOS version.

Use **Quit KeyboardClean** in the menu bar to stop it. During a cleaning session, sleep, screen lock, and user switching end the lock.

Avoid pressing Touch ID or the power button. macOS can still lock the screen or sleep when they are pressed. Caps Lock may still change state. macOS-reserved shortcuts and gestures can vary by Mac and system version. Secure Keyboard Entry can prevent a cleaning session from starting.

Apps that read hardware key state directly can still detect a pressed key. If a voice input app reacts to a single modifier while cleaning, change or turn off that app’s voice shortcut.

KeyboardClean runs offline. It keeps temporary key state in memory to recognize the unlock shortcut and discard remaining events from keys pressed during cleaning.

### Build from source (macOS)

Use macOS 13 or later and Xcode or Command Line Tools with Swift 6.

```sh
./build.sh
open dist/KeyboardClean.app
```

Keep the app at a consistent location after granting permissions. To preserve access across local builds, set `KEYBOARDCLEAN_SIGN_IDENTITY` to the fingerprint of a local Apple Development identity, or save that fingerprint as one line in `.keyboardclean-signing-identity`. Without an identity, the build uses ad-hoc signing and a rebuild can require granting access again.

### Release & Notarization (macOS)

To produce a Universal Binary (`arm64` + `x86_64`) signed with **Developer ID Application** (Hardened Runtime + secure timestamp), notarized with Apple, stapled, and packaged as a `.dmg`:

```sh
# One-time setup: store notarization credentials in your Keychain
xcrun notarytool store-credentials "KeyboardClean-Notary" \
  --apple-id "<your-apple-id>" \
  --team-id "<your-team-id>" \
  --password "<app-specific-password>"

# Build, test, sign, notarize, staple, and create dist/KeyboardClean-<version>-macOS.dmg
KEYBOARDCLEAN_NOTARY_PROFILE="KeyboardClean-Notary" ./scripts/release-macos.sh
```

Pushing a version tag such as `v0.3.0` also triggers `.github/workflows/release.yml` to build and attach release assets to GitHub Releases.

## Windows

Build on Windows 11 x64 with CMake 3.24 or newer and Visual Studio C++ desktop tools. From the repository root, run:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\windows\build.ps1
```

Open `dist\KeyboardClean.exe` from the desktop you want to clean. KeyboardClean presents a frameless optical liquid-glass overlay with a single **Start Cleaning** action and a liquid-filled countdown sphere during cleaning. Click **Start Cleaning** or press and release your lock shortcut (default **Ctrl+Alt+Shift+K**) to start cleaning immediately; hold the same shortcut for two seconds to unlock early. Closing the overlay hides KeyboardClean to the system tray in the background — click the tray icon or press your lock shortcut anytime. Use **Exit** in the tray menu to stop KeyboardClean completely.

Open **Settings** (gear icon in the header, clicking the lock summary card, or **Settings...** in the tray menu) to configure:

- **What to Lock**: toggle **Keyboard** and **Mouse & Trackpad** independently (at least one must stay enabled). When **Mouse & Trackpad** is locked, cleaning auto-unlocks after 60 seconds; when only **Keyboard** is locked, the pointer remains active, **End Cleaning** can be clicked without stealing focus, and cleaning auto-unlocks after 10 minutes. Locking only **Mouse & Trackpad** freezes the pointer without dimming the screen so you can keep typing.
- **Lock & Unlock Shortcut**: click **Change** to record a custom shortcut (requires **Ctrl** + at least one other modifier + a letter, number, or Space) or **Reset** to restore **Ctrl+Alt+Shift+K**.
- **Launch at Login**: registers silent background startup (`--background`) under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.

Windows system shortcuts such as **Ctrl+Alt+Delete** and secure screens remain available. Input methods that read hardware state and system touchpad gestures can behave differently from ordinary application input.

Use **View Last Cleaning Log** in the main window or tray menu after a session. Each session writes a local JSONL file (schema 2) under `%LOCALAPPDATA%\KeyboardClean\Logs` with lock targets, lock state changes, visible top-level windows, foreground app changes, and counts of suppressed input by category. The log also counts raw HID media and system-control reports delivered during the lock. Logs omit window titles and individual key values. Retention is seven days and 10 MB total.

The build runs the session, settings, auto-start, and layout unit tests through CTest. For desktop integration checks, close KeyboardClean and run `.build\windows\Release\KeyboardCleanDesktopTest.exe dist\KeyboardClean.exe` in the logged-in Windows desktop. The test uses an isolated test registry key and disposable probe window and takes roughly 75 seconds, including one full 60-second cleaning timer.

The experimental KMDF standard-keyboard filter has a separate build script at `windows\driver\build.ps1`. Pass the matching extracted 26100 Windows Driver Kit root with `-WdkRoot` and select `-Architecture x64` or `-Architecture arm64`. The script produces an unsigned build artifact for driver development. The application currently uses Win32 hooks. The driver release requires HID media filtering, an authenticated desktop-service connection, signing and installation packaging, and physical keyboard validation.

## Verify

Run `swift test` on macOS for the hold gesture, custom shortcut validation, settings persistence, countdown, release logic, window layering, and pointer event filtering.

- With Accessibility enabled, start cleaning with both **Keyboard** and **Trackpad & Mouse** enabled. Verify that typing, trackpad taps, clicks, drags, scrolling, and pinch or swipe gestures do not reach the editor. Check an external mouse as well. Test both the hold shortcut and the 60-second timeout, then verify that normal input resumes.
- In **Settings**, test locking only **Keyboard** (verifying mouse/trackpad and **End Cleaning** stay usable), locking only **Trackpad & Mouse** (verifying normal typing still reaches the foreground editor while clicks/scrolling/gestures are blocked), and recording a custom shortcut.
- On a Mac with a Touch Bar, verify that **Touch Bar Locked** appears when **Keyboard** is enabled and restores after unlocking, timeout, screen lock, or quit.
- Try unlocking early, holding for a full two seconds, and pressing a stray key during the hold. Repeat the session and check that no characters leak or restart the lock on release.

## Credits & License

The design references [OpenKeyboardCleanTool](https://github.com/max1874/open-keyboard-clean-tool) for session event interception, [macOS KeyboardBlocker](https://github.com/huseyinaslim/macos-keyboardblocker) for the menu bar workflow, and [KCleaner](https://github.com/engagetal/KCleaner) for a timed lock and hold-to-unlock gesture.

The Touch Bar lock follows the system-modal approach described by [BetterTouchTool](https://docs.folivora.ai/docs/actions/action-definitions/#keyboard-clean-mode-lock-keyboard--trackpad-for-cleaning) and demonstrated in [DisableBar](https://github.com/Ri4dH/disablebar).

Released under the [MIT License](LICENSE).
