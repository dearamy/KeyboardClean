<div align="center">

<img src="assets/icon/AppIcon.png" alt="KeyboardClean App Icon" width="104" height="104" />

# KeyboardClean · 擦键盘

**Pause your keyboard, trackpad, mouse, and Touch Bar while you wipe them clean.**  
Native macOS Liquid Glass & frameless Windows 11 glass utility — lightweight, safe, and 100% offline.

[![Latest Release](https://img.shields.io/github/v/release/dearamy/KeyboardClean?style=flat-square&color=0A84FF&label=Release)](https://github.com/dearamy/KeyboardClean/releases/latest)
[![macOS](https://img.shields.io/badge/macOS-13%2B%20Universal-000000?style=flat-square&logo=apple&logoColor=white)](https://github.com/dearamy/KeyboardClean/releases/latest)
[![Apple Notarized](https://img.shields.io/badge/Apple-Notarized-34C759?style=flat-square&logo=apple&logoColor=white)](https://github.com/dearamy/KeyboardClean/releases/latest)
[![Windows](https://img.shields.io/badge/Windows-11%20x64-0078D4?style=flat-square&logo=windows&logoColor=white)](https://github.com/dearamy/KeyboardClean/releases/latest)
[![License: MIT](https://img.shields.io/github/license/dearamy/KeyboardClean?style=flat-square&color=5856D6)](LICENSE)

[Product Page](https://dearamy.github.io/KeyboardClean/) · [Promo Video](#promo-video) · [Support](https://dearamy.github.io/KeyboardClean/support.html) · [Download](#download) · [Screenshots](#screenshots) · [Features](#features) · [macOS](#macos) · [Windows](#windows) · [Build from Source](#build-from-source)

<br />

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/screenshots/macos-ready-dark.png" />
  <source media="(prefers-color-scheme: light)" srcset="assets/screenshots/macos-ready-light.png" />
  <img src="assets/screenshots/macos-ready-dark.png" alt="KeyboardClean on macOS" width="680" />
</picture>

</div>

---

## Promo Video

<div align="center">
  <a href="https://dearamy.github.io/KeyboardClean/#promo">
    <img src="docs/media/keyboardclean-promo-card.jpg" alt="Watch the 15-second KeyboardClean promo video" width="680" />
  </a>
  <br />
  <sub>
    <strong>15s Product Promo (English Voiceover &amp; Native Sound)</strong> —
    <a href="https://dearamy.github.io/KeyboardClean/#promo">Play on Product Page</a> ·
    <a href="https://dearamy.github.io/KeyboardClean/media/keyboardclean-promo.mp4">Direct MP4 (720p)</a>
  </sub>
</div>

---

## Download

Grab the latest prebuilt release from **[GitHub Releases](https://github.com/dearamy/KeyboardClean/releases/latest)**:

| Platform | Compatibility | Download | Distribution |
| :--- | :--- | :--- | :--- |
| **macOS** | macOS 13+ (Apple Silicon & Intel Universal) | `KeyboardClean-<version>-macOS.dmg` | Signed with **Developer ID** & **Apple Notarized** |
| **Windows** | Windows 11 (x64) | `KeyboardClean-<version>-Windows-x64.zip` | Portable ZIP — extract and run `KeyboardClean.exe` |

- **macOS install**: Open the `.dmg`, drag **KeyboardClean** into **Applications**, and launch it from the Applications folder.
- **Checksums**: Every release includes a unified `SHA256SUMS.txt` file for verifying both macOS and Windows packages.

> [!IMPORTANT]
> Use **v0.3.1 or later** for the updated macOS keyboard-lock safeguards, full-lock window behavior, and mouse side-button checks.

### Editions

| Edition | Purpose | Availability |
| :--- | :--- | :--- |
| **KeyboardClean Direct** · macOS 13+ / Windows 11 | Pause keyboard and pointer input while cleaning; includes supported Mac Touch Bars | [GitHub Releases](https://github.com/dearamy/KeyboardClean/releases/latest) and source |
| **KeyboardClean Screen Care** · macOS 14+ | Multi-display cleaning surfaces, pixel/dust inspection, and a foreground in-app key guard | Standalone sandboxed target for the Mac App Store; [product details](https://dearamy.github.io/KeyboardClean/#screen-care) and [local build](#screen-care-sandboxed-macos-edition) |

Screen Care handles ordinary typing directed at its own foreground window. Use Direct when you need system-wide input filtering, subject to the [hardware and system notes](#macos).

---

## Screenshots

<table>
  <tr>
    <td align="center" width="50%">
      <img src="assets/screenshots/macos-ready-dark.png" alt="KeyboardClean main window in Dark Mode" width="100%" />
      <br />
      <sub><strong>Main Window (Dark Mode)</strong> — One-click start, active lock summary, and global shortcut keycaps</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/screenshots/macos-locked-dark.png" alt="KeyboardClean active cleaning countdown orb" width="100%" />
      <br />
      <sub><strong>Cleaning in Progress</strong> — Floating HUD with continuous 60/120Hz countdown ring and 2s hold-to-unlock</sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="assets/screenshots/macos-settings-dark.png" alt="KeyboardClean settings view" width="100%" />
      <br />
      <sub><strong>Settings</strong> — Independent Keyboard / Pointer toggles, custom shortcut recorder, and Launch at Login</sub>
    </td>
    <td align="center" width="50%">
      <img src="assets/screenshots/macos-ready-light.png" alt="KeyboardClean main window in Light Mode" width="100%" />
      <br />
      <sub><strong>Adaptive Light Mode</strong> — Native Liquid Glass automatically adapts to macOS Light and Dark appearances</sub>
    </td>
  </tr>
</table>

---

## Features

- **Native macOS Liquid Glass** — Built with `NSGlassEffectView` and SwiftUI Liquid Glass on macOS 26+, with native system vibrancy on macOS 13–15. On Windows 11, renders a frameless optical liquid-glass overlay.
- **Smart Window Layering** — Behaves like a normal desktop window while idle; promotes to a floating HUD only while cleaning is active so the countdown stays visible.
- **Smooth Continuous Countdown** — 60/120Hz glowing progress ring with monospaced rolling digits that never jump or flicker, paired with a 2-second hold-to-unlock progress bar.
- **Selective Input Locking** — Toggle **Keyboard** (including the **Touch Bar** on supported Macs) and **Trackpad & Mouse** independently. Auto-unlocks after **60 seconds** when the pointer is locked, or **10 minutes** when only the keyboard is locked.
- **Custom Global Shortcut** — Record your preferred lock/unlock shortcut (defaults: `⌃⌥⌘K` on macOS, `Ctrl+Alt+Shift+K` on Windows) and optionally enable **Launch at Login**.
- **Optional trackpad gestures** — KeyboardClean Direct for macOS v0.4.0 adds three-finger middle click and one-finger double-tap dragging with immediate release. Both gestures are off by default and pause during cleaning.
- **Offline & Automatic Recovery** — Zero network requests and zero telemetry. Restores input on timeout, sleep, screen lock, and user switching; combined keyboard + pointer locks also end if the app loses foreground access.

---

## macOS

### Quick Start

1. **Grant input control access**: Launch KeyboardClean and approve the macOS input control prompt. If no prompt appears, click **Open Privacy & Security** (listed as **Accessibility** or **Device Control and Data Access** depending on macOS version), enable KeyboardClean, and click **Check Again**. If an old build entry is rejected, remove it and add the app revealed by **Show App in Finder**. If locking still cannot start, verify **Input Monitoring** and reopen KeyboardClean.
2. **Customize in Settings** (gear icon or **Settings…** in the menu bar):
   - **What to Lock**: Independently toggle **Keyboard** (also locks the Touch Bar on supported Macs) and **Trackpad & Mouse** (at least one must stay enabled).
   - **Lock & Unlock Shortcut**: Record any combination of **⌘** + at least one other modifier + a letter, number, or Space (default **`⌃⌥⌘K`**), or click **Reset**.
   - **Trackpad → Three-Finger Middle Click** (optional): Lightly tap the trackpad with three fingers to middle-click at the pointer, for example to open a link in a new tab.
   - **Trackpad → Double-Tap Drag** (optional): Tap once, touch again with one finger and slide. Lift to drop immediately. In System Settings, enable **Trackpad → Tap to click** and disable **Accessibility → Pointer Control → Trackpad Options → Use trackpad for dragging**. The second tap window is 100–300 ms (default 150 ms). A shorter interval reduces the wait for ordinary single taps. Try the handle in Settings before moving files.
   - **Launch at Login**: Enable or manage startup directly via macOS Login Items.
3. **Start cleaning**: Press and release your lock shortcut or click **Start Cleaning**. The macOS global shortcut **always locks the keyboard**, even if a previous button session selected only the pointer; it also locks the pointer when selected. Wait for **Keyboard Locked** before wiping keys. To keep typing while cleaning only the pointer, explicitly click **Lock Pointer Only**; its window warns **Keyboard Not Locked**.
4. **Unlock**: Hold your lock shortcut for **2 seconds** or let the countdown finish. When only **Keyboard** is locked, the pointer remains active, you can click **End Cleaning**, and the lock auto-ends after 10 minutes. When **Trackpad & Mouse** is locked, cleaning auto-ends after 60 seconds (when both are locked, KeyboardClean comes to the front to freeze the cursor and restores input if it loses focus).

Use **Quit KeyboardClean** from the menu bar icon to exit. Sleep, screen lock, and fast user switching always end an active cleaning session automatically.

> [!NOTE]
> **Hardware & System Notes (macOS)**
> - **Trackpad gestures**: If a tap also opens Look Up, change **System Settings → Trackpad → Look up & data detectors** to a one-finger force click. Three-finger dragging and other gesture utilities may also conflict. KeyboardClean does not change your system settings.
> - **Gesture switches**: Both start off, are also available in the menu bar, and pause during cleaning or shortcut recording. To return to macOS dragging, turn off Double-Tap Drag and restore Use trackpad for dragging in System Settings.
> - **Touch Bar**: Locking **Keyboard** on Touch Bar Macs replaces its strip with **Touch Bar Locked** until unlocked. Wait for that label before wiping. Because this uses an undocumented macOS API, availability can vary across macOS versions.
> - **Hardware keys & Secure Input**: Avoid pressing **Touch ID** or the power button (macOS can still lock or sleep). Caps Lock may still toggle state, and active **Secure Keyboard Entry** (e.g., focused password fields) can prevent locking from starting.
> - **Direct-hardware apps**: Apps that read hardware key state directly (such as single-modifier voice dictation shortcuts) may still detect pressed modifiers while cleaning.
> - **Lock verification**: Cleaning requires a HID-level filtering tap covering keys, modifiers, media controls and the selected pointer's clicks, movement, scrolling and HID gestures. AppKit-only gesture types are requested where macOS supports them. KeyboardClean refuses to start if required coverage or a required Touch Bar lock cannot be established. If macOS disables the tap or the cleaning window disappears, cleaning ends and an interruption notice appears; stop wiping when that happens.
> - **Privacy**: KeyboardClean runs completely offline. Temporary key state stays strictly in memory to recognize the unlock hold and drain stray key-up events.

---

## Windows

Open `KeyboardClean.exe` from the desktop you want to clean. On Windows 11, KeyboardClean renders a frosted macOS-aligned Liquid Glass overlay with a **Start Cleaning** button and a frosted circular countdown ring while locked, automatically following your active monitor and virtual desktop.

- **Lock & Unlock**: Click **Start Cleaning** or press and release **`Ctrl+Alt+Shift+K`** to start immediately; hold the same shortcut for **2 seconds** to unlock early (or press **Esc** while the preparing window is focused; shortcut-launched preparation preserves your active app's focus).
- **System Tray & Auto-Hide**: Closing the window hides KeyboardClean to the system tray so your global shortcut stays ready. When a cleaning session ends normally (timeout, 2-second shortcut hold, **End Cleaning**, **Esc** while the preparing window is focused, or Windows session/power lock), the overlay automatically returns to the system tray; if an interruption or permission/display error occurs, a non-topmost, non-activating notice window stays visible. Click the tray icon anytime to reopen, or use **Exit** in the tray menu to quit.
- **Settings** (gear icon, clicking the lock summary card, or **Settings…** in the tray menu):
  - **What to Lock**: Toggle **Keyboard** and **Mouse & Trackpad** independently (`60s` auto-unlock with pointer locked; `10m` keyboard-only with non-focus-stealing **End Cleaning**; pointer-only freezes the cursor without dimming the screen).
  - **Lock & Unlock Shortcut**: Click **Change** to record **Ctrl** + another modifier + a letter, number, or Space, or **Reset** to restore `Ctrl+Alt+Shift+K`.
  - **Launch at Login**: Registers silent background startup (`--background`) under `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`.

Windows system shortcuts such as **Ctrl+Alt+Delete** and secure screens remain available.

If a Bluetooth keyboard stays disconnected during a keyboard lock, the countdown shows its name and how to switch back. Recognized models with a reported slot show its default shortcut. Reconnecting the keyboard clears the notice, including when Windows recognizes a different slot on the same Q101.

<details>
<summary><strong>Windows Diagnostics, Integration Tests & Experimental KMDF Driver</strong></summary>

- **Cleaning Logs**: Use **View Last Cleaning Log** in the main window or tray menu after a session. Each session writes a local JSONL log (schema 2) under `%LOCALAPPDATA%\KeyboardClean\Logs` recording lock targets, state transitions, visible top-level windows, foreground app changes, suppressed input counts by category, and raw HID media/system-control report counts. Window titles and individual key values are never recorded. Retention is 7 days / 10 MB total.
- **Desktop Integration Test**: Close KeyboardClean and run `.build\windows\Release\KeyboardCleanDesktopTest.exe dist\KeyboardClean.exe` in a logged-in Windows desktop session (~75s including a full 60-second timer, using an isolated test registry key and disposable probe window). Pass `--allow-virtual-desktop-shortcuts` to run the non-destructive two-virtual-desktop migration round-trip across 2 pre-existing virtual desktops (using only `Win+Ctrl+Left`/`Right`, never creating or closing desktops), or pass `--disposable-virtual-desktop-session` in an isolated single-desktop disposable test session to create and close a temporary second desktop (`Win+Ctrl+D` / `Win+Ctrl+F4`).
- **Experimental KMDF Driver**: A separate build script for the experimental KMDF standard-keyboard filter lives at [`windows/driver/build.ps1`](windows/driver/build.ps1). Pass a matching extracted 26100 Windows Driver Kit root via `-WdkRoot` and select `-Architecture x64` or `-Architecture arm64`. The app currently uses Win32 hooks; driver production release requires HID media filtering, an authenticated desktop-service channel, driver signing/packaging, and physical keyboard validation.

</details>

---

## Build from Source

### macOS

Requires **macOS 13+** and Xcode or Command Line Tools providing **Swift 6**.

```sh
# Run unit tests
swift test

# Fast incremental local app (reuses debug test artifacts)
./build.sh --debug

# Build release bundle -> dist/KeyboardClean.app
./build.sh
open dist/KeyboardClean.app
```

Keep the app at a consistent path after granting permissions. To preserve Accessibility / Input Monitoring permissions across local rebuilds, set `KEYBOARDCLEAN_SIGN_IDENTITY` to a signing certificate fingerprint or store it on a single line in `.keyboardclean-signing-identity` (gitignored).

For a quick build without a Keychain signing prompt, use `KEYBOARDCLEAN_SIGN_IDENTITY="-" ./build.sh --debug`. Keep that ad-hoc build separate from the signed app you use for input permissions. Build scripts stop stalled signing calls after a bounded wait; set `KEYBOARDCLEAN_CODESIGN_TIMEOUT` to change that limit. Debug, native release, and Universal builds keep separate compilation caches.

#### Screen Care: sandboxed macOS edition

Requires macOS 14+. This target shares the window and icon utilities but does not link Direct's global input hooks or Touch Bar bridge.

```sh
swift test --package-path AppStore
./scripts/build-app-store.sh --debug
# Output: dist/app-store/KeyboardClean Screen Care.app
```

Use `./scripts/build-app-store.sh` for a native release build. The script caches compiled icon assets across rebuilds. When changing shared core code, run both the root and AppStore test suites.

#### Signed & Notarized Universal Release DMG

To build a Universal Binary (`arm64` + `x86_64`), sign with **Developer ID Application** (Hardened Runtime + secure timestamp), notarize with Apple, staple, and package `dist/KeyboardClean-<version>-macOS.dmg`:

```sh
# One-time setup: store notarization credentials in Keychain
xcrun notarytool store-credentials "KeyboardClean-Notary" \
  --key "/path/to/AuthKey_<KEY_ID>.p8" \
  --key-id "<KEY_ID>" \
  --issuer "<ISSUER_UUID>"

# Build, test, sign, notarize, staple, and create DMG + SHA-256
KEYBOARDCLEAN_NOTARY_PROFILE="KeyboardClean-Notary" ./scripts/release-macos.sh
```

Pushing a version tag (e.g., `v0.3.1`) triggers [`.github/workflows/release.yml`](.github/workflows/release.yml) to build and publish release artifacts to GitHub Releases.

### Windows

Requires **Windows 11 x64**, **CMake 3.24+**, and **Visual Studio C++** desktop tools:

```powershell
powershell.exe -NoProfile -ExecutionPolicy Bypass -File .\windows\build.ps1
```

This builds `dist\KeyboardClean.exe` and runs the CTest suite for session logic, settings, auto-start, and layout.

---

<details>
<summary><strong>Manual Verification Checklist (macOS)</strong></summary>

Run `swift test` for hold-gesture logic, custom shortcut validation, settings persistence, countdown timing, release draining, window presentation, and pointer event filtering, then verify manually:

- Hover over the menu bar icon, then move into another app and click. Confirm the other app receives the first click. Open and dismiss the status menu, and check the icon's size and position as cleaning starts and ends.
- Enable **Three-Finger Middle Click** and lightly tap a browser link. Check that exactly one new tab opens. Verify that swiping, resting fingers, physical clicks, and an external mouse don't trigger a middle click. Check that the gesture pauses during cleaning and shortcut recording, resumes after unlock and wake, and stays off after disabling it and relaunching.
- Enable **Double-Tap Drag** and drag the test handle in **Settings → Trackpad**. Verify it releases on lift and stays put when you immediately move the pointer. Check Finder single selection, double-tap to open, text selection, physical dragging, two-finger scrolling and three-finger middle click. Verify that a pending release is cleared on sleep, quit or entry into cleaning.
- With Accessibility enabled, start cleaning with both **Keyboard** and **Trackpad & Mouse** enabled. Confirm typing, trackpad taps, clicks, drags, scrolling, pinch/swipe gestures, and an external mouse do not reach other apps. Test both the 2-second hold shortcut and the 60-second timeout, then verify normal input resumes cleanly.
- In **Settings**, test locking only **Keyboard** (confirming pointer and **End Cleaning** stay usable), locking only **Trackpad & Mouse** (confirming typing reaches the foreground editor while pointer input is blocked), and recording a custom shortcut.
- Save a **Trackpad & Mouse Only** selection, then use the global shortcut: confirm **Keyboard Locked**, blocked `⌘Space`, modifier/Fn changes and media keys, and a full keyboard + pointer lock. Explicit **Lock Pointer Only** must keep typing usable and prominently warn **Keyboard Not Locked**. The saved button selection must remain unchanged.
- Verify an unavailable or incomplete HID tap or failed Touch Bar presentation never shows **Keyboard Locked**. During a lock, disable its event tap, hide its HUD, or revoke input access: confirm the interruption notice and restored input. Direct-hardware shortcuts and physical Touch ID / power keys remain outside the event-tap guarantee.
- On a Touch Bar Mac, confirm **Touch Bar Locked** appears when **Keyboard** is locked and restores after unlocking, timeout, screen lock, or quit.
- Test releasing early, holding the full 2 seconds, and pressing a stray key mid-hold. Repeat a session to ensure no leaked characters or accidental re-triggers occur.

</details>

---

## Credits & License

- Session event interception, menu bar workflow, and timed hold-to-unlock design reference [OpenKeyboardCleanTool](https://github.com/max1874/open-keyboard-clean-tool), [macOS KeyboardBlocker](https://github.com/huseyinaslim/macos-keyboardblocker), and [KCleaner](https://github.com/engagetal/KCleaner).
- System-modal Touch Bar locking follows the approach described by [BetterTouchTool](https://docs.folivora.ai/docs/actions/action-definitions/#keyboard-clean-mode-lock-keyboard--trackpad-for-cleaning) and demonstrated in [DisableBar](https://github.com/Ri4dH/disablebar).

Released under the [MIT License](LICENSE).
