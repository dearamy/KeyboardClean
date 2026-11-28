# Repository Guidelines

## Project Structure

KeyboardClean (Chinese name: 擦键盘) is a Swift Package Manager executable for macOS. App code lives in `Sources/KeyboardClean/`. `KeyboardCleanApp.swift` and `CleaningView.swift` handle the AppKit menu bar and SwiftUI window. `SessionController.swift` coordinates the session lifecycle, `CleaningSession.swift` defines timing and unlock rules, and `InputBlocker.swift`, `InputAccess.swift`, and `HotKeyManager.swift` handle system input and permissions. XCTest files live in `Tests/KeyboardCleanTests/`. The app uses system symbols for icons, and the root `Info.plist` supplies bundle metadata.

## Build and Run

Use macOS 13 or later with Xcode or Command Line Tools that provide Swift 6. `Package.swift` sets the source language mode to Swift 5.

- `swift build` compiles the debug executable.
- `./build.sh` builds the release executable and packages and signs `dist/KeyboardClean.app`.
- `open dist/KeyboardClean.app` launches the bundled app for manual checks.

Keep the app at a stable path when testing macOS input permissions. To preserve permissions across rebuilds, set `KEYBOARDCLEAN_SIGN_IDENTITY` or use the ignored `.keyboardclean-signing-identity` file as described in `README.md`.

## Coding Style

Use four spaces for indentation, UpperCamelCase for types, and lowerCamelCase for methods, properties, and enum cases. Follow the surrounding Swift formatting. Keep timing and unlock rules in `CleaningSession` so they can be tested with explicit timestamps.

## Testing

Run `swift test` for the XCTest suite. Use `xcrun swift test` to invoke the selected Xcode toolchain directly. Name test files `<Type>Tests.swift` and methods `test<Behavior>`, such as `testEarlyReleaseOfKeyOrModifierCancelsHold`. Cover changes to timeouts, shortcut handling, and event filtering with focused regression tests. For input or lifecycle changes, follow the `README.md` verification checklist on macOS. Check both cleaning modes and confirm that normal input resumes after unlocking, timeout, and session interruption.

## Branches and Worktrees

Work in the current checkout by default. Creating a branch or adding a Git worktree requires explicit user approval. When a command creates both, such as `git worktree add -b`, the approval must cover both.

## Commits and Pull Requests

Commit each independently reviewable milestone once its checks pass. Stage only the changes for that milestone, review `git diff --cached`, and commit before starting the next milestone.

Use short, imperative commit subjects with `feat:` or `fix:`, as in `fix: clarify cleaning mode choices`. In pull requests, describe the user-visible change, link any related issue, and report automated and manual verification. Include screenshots for visible menu or window changes.
