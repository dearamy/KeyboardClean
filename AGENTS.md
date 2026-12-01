# Repository Guidelines

## Project Structure

KeyboardClean (Chinese name: 擦键盘) is a Swift Package Manager project for macOS (with a Windows client under `windows/`). Direct macOS app code lives in `Sources/KeyboardClean/`, shared UI/icon/core utilities live in `Sources/KeyboardCleanCore/` (including the custom vector `MenuBarIcon`), and Touch Bar integration lives in `Sources/TouchBarBridge/`. The standalone sandboxed Mac App Store edition (`KeyboardClean Screen Care`) lives under `AppStore/`. XCTest suites live in `Tests/KeyboardCleanTests/`, `Tests/KeyboardCleanCoreTests/`, and `AppStore/Tests/`. Root `Info.plist` and `Resources/AppStore/Info.plist` supply bundle metadata.

## Build and Run

Use macOS 13 or later with Xcode or Command Line Tools that provide Swift 6 (macOS 14+ for `AppStore/`). `Package.swift` sets the source language mode to Swift 5.

- `swift build` compiles the debug executable.
- `./build.sh --debug` builds a fast incremental debug `dist/KeyboardClean.app` (preferred for rapid local iteration; reuses `swift test` debug artifacts).
- `./build.sh` builds a native release `dist/KeyboardClean.app` (no network timestamp); use `./build.sh --release` only for Universal + Developer ID release builds.
- `./scripts/build-app-store.sh [--debug] [--universal]` builds `dist/app-store/KeyboardClean Screen Care.app` (caches compiled `Assets.car` across rebuilds).
- `open dist/KeyboardClean.app` launches the bundled app for manual checks.

Keep the app at a stable path when testing macOS input permissions. To preserve permissions across rebuilds, set `KEYBOARDCLEAN_SIGN_IDENTITY` or use the ignored `.keyboardclean-signing-identity` file as described in `README.md`. For quick local verification without Keychain signing prompts, pass `KEYBOARDCLEAN_SIGN_IDENTITY="-"`; both build scripts fail fast on stalled `codesign` calls (override via `KEYBOARDCLEAN_CODESIGN_TIMEOUT`).

## Coding Style

Use four spaces for indentation, UpperCamelCase for types, and lowerCamelCase for methods, properties, and enum cases. Follow the surrounding Swift formatting. Keep timing and unlock rules in `CleaningSession` so they can be tested with explicit timestamps.

## Testing

Run `swift test` (and `swift test --package-path AppStore` when touching shared core or MAS code) for the XCTest suites. Use `xcrun swift test` to invoke the selected Xcode toolchain directly. Name test files `<Type>Tests.swift` and methods `test<Behavior>`, such as `testEarlyReleaseOfKeyOrModifierCancelsHold`. Cover changes to timeouts, shortcut handling, and event filtering with focused regression tests. For input or lifecycle changes, follow the `README.md` verification checklist on macOS. Check both cleaning modes and confirm that normal input resumes after unlocking, timeout, and session interruption.

## Agent & Session Hygiene

- Split unrelated milestones (Direct app changes, MAS `AppStore/` work, App Store Connect / GitHub Pages web operations) into separate threads and compact around 150K–200K context tokens rather than letting one thread drift into 500K auto-compaction.
- Prefer CLI/API scripts over serial browser clicking for release/store tasks; keep screenshot visual QA in isolated subagents rather than loading multiple PNGs into a large main context.
- For noisy `swift test` / `xcodebuild` commands, prefer compact check runners over raw shell loops, and avoid `--release` / `--universal` during inner dev loops.

## Branches and Worktrees

Work in the current checkout by default. Creating a branch or adding a Git worktree requires explicit user approval. When a command creates both, such as `git worktree add -b`, the approval must cover both.

## Commits and Pull Requests

Commit each independently reviewable milestone once its checks pass. Stage only the changes for that milestone, review `git diff --cached`, and commit before starting the next milestone.

Use short, imperative commit subjects with `feat:` or `fix:`, as in `fix: clarify cleaning mode choices`. In pull requests, describe the user-visible change, link any related issue, and report automated and manual verification. Include screenshots for visible menu or window changes.
