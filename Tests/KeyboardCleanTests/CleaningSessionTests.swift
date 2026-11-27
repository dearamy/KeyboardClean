import Carbon.HIToolbox
import CoreGraphics
import XCTest
@testable import KeyboardClean

final class CleaningSessionTests: XCTestCase {
    func testHoldingShortcutUnlocksAfterTwoSecondsEvenWithKeyRepeat() {
        var session = CleaningSession(startedAt: 100, targets: .keyboardOnly)
        XCTAssertTrue(session.receive(shortcutDown(), at: 101))
        XCTAssertTrue(session.receive(shortcutDown(repeated: true), at: 102))

        XCTAssertEqual(session.holdProgress(at: 102), 0.5)
        XCTAssertNil(session.endReason(at: 102.99))
        XCTAssertEqual(session.endReason(at: 103), .shortcut)
    }

    func testReleaseAfterThresholdStillUnlocksBeforeNextTimerTick() {
        var session = CleaningSession(startedAt: 100, targets: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        session.receive(.up(CleaningShortcut.defaultLock.key), at: 103.01)

        XCTAssertEqual(session.endReason(at: 103.05), .shortcut)
    }

    func testEarlyReleaseOfKeyOrModifierCancelsHold() {
        for release in [KeyboardInput.up(CleaningShortcut.defaultLock.key), .modifiers([.maskCommand, .maskControl])] {
            var session = CleaningSession(startedAt: 100, targets: .keyboardOnly)
            session.receive(shortcutDown(), at: 101)
            session.receive(release, at: 102.9)

            XCTAssertEqual(session.holdProgress(at: 104), 0)
            XCTAssertNil(session.endReason(at: 104))
        }
    }

    func testStrayKeyCancelsHoldAndRepeatsCannotRestartIt() {
        var session = CleaningSession(startedAt: 100, targets: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        session.receive(.down(0, flags: CleaningShortcut.defaultLock.flags, repeated: false), at: 102)
        session.receive(.up(0), at: 102.1)
        session.receive(shortcutDown(repeated: true), at: 102.2)
        XCTAssertNil(session.endReason(at: 105))

        session.receive(.up(CleaningShortcut.defaultLock.key), at: 105)
        session.receive(shortcutDown(), at: 106)
        XCTAssertEqual(session.endReason(at: 108), .shortcut)
    }

    func testRepeatWithoutInitialPressAndShortcutWithExtraModifierCannotUnlock() {
        var session = CleaningSession(startedAt: 100, targets: .keyboardOnly)
        session.receive(shortcutDown(repeated: true), at: 101)
        XCTAssertNil(session.endReason(at: 104))

        session.receive(.up(CleaningShortcut.defaultLock.key), at: 104)
        session.receive(.down(CleaningShortcut.defaultLock.key,
                              flags: CleaningShortcut.defaultLock.flags.union(.maskShift), repeated: false), at: 105)
        XCTAssertNil(session.endReason(at: 108))
    }

    func testCustomTwoModifierShortcutUnlocksAndRejectsExtraModifier() {
        let custom = CleaningShortcut(key: CGKeyCode(kVK_ANSI_L), flags: [.maskCommand, .maskShift])
        XCTAssertTrue(custom.isValid)

        var session = CleaningSession(startedAt: 100, targets: .both, shortcut: custom)
        session.receive(.down(custom.key, flags: custom.flags, repeated: false), at: 101)
        XCTAssertEqual(session.endReason(at: 103), .shortcut)

        var extra = CleaningSession(startedAt: 100, targets: .both, shortcut: custom)
        extra.receive(.down(custom.key, flags: custom.flags.union(.maskAlternate), repeated: false), at: 101)
        XCTAssertNil(extra.endReason(at: 104))
    }

    func testPointerOnlyPassesThroughTypingAndSwallowsOnlyUnlockPrimaryKey() {
        let custom = CleaningShortcut(key: CGKeyCode(kVK_ANSI_L), flags: [.maskCommand, .maskShift])
        var session = CleaningSession(startedAt: 100, targets: .pointerOnly, shortcut: custom)

        // Normal keys, modifiers, and media keys pass through
        XCTAssertFalse(session.receive(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false), at: 100.1))
        XCTAssertFalse(session.receive(.up(CGKeyCode(kVK_ANSI_A)), at: 100.2))
        XCTAssertFalse(session.receive(.down(custom.key, flags: [], repeated: false), at: 100.3))
        XCTAssertFalse(session.receive(.up(custom.key), at: 100.4))
        XCTAssertFalse(session.receive(.modifiers(custom.flags), at: 100.5))
        XCTAssertFalse(session.receive(.media, at: 100.6))

        // Exact unlock chord swallows primary key & its repeat, even after stray key cancels hold
        XCTAssertTrue(session.receive(.down(custom.key, flags: custom.flags, repeated: false), at: 101))
        XCTAssertTrue(session.receive(.down(custom.key, flags: custom.flags, repeated: true), at: 101.5))
        XCTAssertFalse(session.receive(.down(CGKeyCode(kVK_ANSI_X), flags: custom.flags, repeated: false), at: 101.6))
        XCTAssertFalse(session.receive(.up(CGKeyCode(kVK_ANSI_X)), at: 101.7))
        XCTAssertTrue(session.receive(.down(custom.key, flags: custom.flags, repeated: true), at: 101.8))
        XCTAssertTrue(session.receive(.up(custom.key), at: 101.9))
        XCTAssertNil(session.endReason(at: 104))

        // Fresh 2s hold unlocks, and release filter only suppresses the primary key (not modifiers!)
        XCTAssertTrue(session.receive(.down(custom.key, flags: custom.flags, repeated: false), at: 105))
        XCTAssertEqual(session.endReason(at: 107), .shortcut)
        var filter = session.releaseFilter(at: 107)
        XCTAssertFalse(filter.suppresses(.modifiers([]), at: 107.1))
        XCTAssertTrue(filter.suppresses(.down(custom.key, flags: custom.flags, repeated: true), at: 107.2))
        XCTAssertTrue(filter.suppresses(.up(custom.key), at: 107.3))
        XCTAssertTrue(filter.isFinished(at: 107.3))
    }

    func testMediaKeyCancelsShortcutHold() {
        for targets in [LockTargets.keyboardOnly, .pointerOnly] {
            var session = CleaningSession(startedAt: 100, targets: targets)
            XCTAssertTrue(session.receive(shortcutDown(), at: 101))
            XCTAssertEqual(session.receive(.media, at: 102), targets.includesKeyboard)
            XCTAssertEqual(session.holdProgress(at: 102.5), 0)
            XCTAssertNil(session.endReason(at: 104))
        }
    }

    func testCountdownAndDurationLimits() {
        let kbSession = CleaningSession(startedAt: 100, targets: .keyboardOnly)
        XCTAssertEqual(kbSession.secondsRemaining(at: 100), 600)
        XCTAssertEqual(kbSession.secondsRemaining(at: 699.9), 1)
        XCTAssertNil(kbSession.endReason(at: 699.9))
        XCTAssertEqual(kbSession.secondsRemaining(at: 700), 0)
        XCTAssertEqual(kbSession.endReason(at: 700), .timeout)

        for targets in [LockTargets.both, .pointerOnly] {
            let session = CleaningSession(startedAt: 100, targets: targets)
            XCTAssertEqual(session.secondsRemaining(at: 100), 60)
            XCTAssertNil(session.endReason(at: 159.99))
            XCTAssertEqual(session.endReason(at: 160), .timeout)
        }
    }

    func testShortcutValidationAndPacking() {
        XCTAssertEqual(CleaningShortcut.validate(key: CGKeyCode(kVK_ANSI_K), flags: [.maskCommand, .maskControl]), .valid)
        XCTAssertEqual(CleaningShortcut.validate(key: CGKeyCode(kVK_Space), flags: [.maskCommand, .maskShift]), .valid)
        XCTAssertEqual(CleaningShortcut.validate(key: CGKeyCode(kVK_ANSI_K), flags: [.maskControl, .maskShift]), .needsCommand)
        XCTAssertEqual(CleaningShortcut.validate(key: CGKeyCode(kVK_ANSI_K), flags: [.maskCommand]), .needsTwoModifiers)
        XCTAssertEqual(CleaningShortcut.validate(key: CGKeyCode(kVK_ANSI_K), flags: [.maskCommand, .maskShift, .maskSecondaryFn]), .disallowedModifier)
        XCTAssertEqual(CleaningShortcut.validate(key: CGKeyCode(kVK_Escape), flags: [.maskCommand, .maskShift]), .unsupportedKey)

        let custom = CleaningShortcut(key: CGKeyCode(kVK_Space), flags: [.maskCommand, .maskAlternate])
        XCTAssertEqual(CleaningShortcut(packed: custom.packed), custom)
    }

    func testSettingsStoreMigrationAndRoundTrip() {
        let suiteName = "KeyboardCleanTests.\(UUID().uuidString)"
        guard let defaults = UserDefaults(suiteName: suiteName) else {
            return XCTFail("Could not create isolated UserDefaults suite")
        }
        defer { defaults.removePersistentDomain(forName: suiteName) }

        let store = SettingsStore(defaults: defaults)
        XCTAssertEqual(store.load(), AppSettings(targets: .both, shortcut: .defaultLock))

        // Legacy migration: lockTrackpadAndMouse = false -> keyboardOnly
        defaults.set(false, forKey: "lockTrackpadAndMouse")
        XCTAssertEqual(store.load().targets, .keyboardOnly)

        // Save pointerOnly & custom shortcut
        let custom = CleaningShortcut(key: CGKeyCode(kVK_ANSI_L), flags: [.maskCommand, .maskShift])
        XCTAssertTrue(store.saveTargets(.pointerOnly))
        XCTAssertTrue(store.saveShortcut(custom))
        XCTAssertEqual(store.load(), AppSettings(targets: .pointerOnly, shortcut: custom))

        // Reject invalid writes & recover from corrupt values
        XCTAssertFalse(store.saveTargets(LockTargets(keyboard: false, pointer: false)))
        defaults.set(0, forKey: "lockTargetsMask")
        defaults.set(0, forKey: "lockShortcutPacked")
        XCTAssertEqual(store.load(), AppSettings(targets: .both, shortcut: .defaultLock))
    }

    func testReleaseFilterSuppressesOldKeyTailsAndLetsNewPressesThrough() {
        var session = CleaningSession(startedAt: 100, targets: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        var filter = session.releaseFilter(at: 103)

        XCTAssertTrue(filter.suppresses(shortcutDown(repeated: true), at: 103.1))
        XCTAssertFalse(filter.suppresses(.down(0, flags: [], repeated: false), at: 103.2))
        XCTAssertFalse(filter.suppresses(.up(0), at: 103.3))
        XCTAssertTrue(filter.suppresses(.up(CleaningShortcut.defaultLock.key), at: 103.4))
        XCTAssertTrue(filter.suppresses(.modifiers([]), at: 103.5))
        XCTAssertTrue(filter.isFinished(at: 103.5))
    }

    func testReleaseFilterExpiresAndDoesNotCarryIntoNextSession() {
        var first = CleaningSession(startedAt: 100, targets: .keyboardOnly)
        first.receive(shortcutDown(), at: 101)
        var filter = first.releaseFilter(at: 103)
        XCTAssertTrue(filter.isFinished(at: 104.5))
        XCTAssertFalse(filter.suppresses(shortcutDown(repeated: true), at: 104.5))

        let next = CleaningSession(startedAt: 104.5, targets: .keyboardOnly)
        XCTAssertEqual(next.holdProgress(at: 105), 0)
        XCTAssertTrue(next.releaseFilter(at: 105).isFinished(at: 105))
    }

    func testHoldingBeyondUnlockOrTimeoutKeepsOnlySwallowedKeyFilteredUntilRelease() {
        // Timeout while user just started pressing the unlock shortcut (t = 159.5, timeout at t = 160)
        var session = CleaningSession(startedAt: 100, targets: .pointerOnly)
        XCTAssertTrue(session.receive(shortcutDown(), at: 159.5))
        XCTAssertEqual(session.endReason(at: 160), .timeout)
        var filter = session.releaseFilter(at: 160)

        // Repeated key presses extend inactivity timeout well past 1.5s, while new keys pass through
        for step in 1...10 {
            let t = 160.0 + Double(step) * 0.4
            XCTAssertFalse(filter.isFinished(at: t))
            XCTAssertTrue(filter.suppresses(shortcutDown(repeated: true), at: t))
        }
        XCTAssertFalse(filter.suppresses(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false), at: 164.1))
        XCTAssertFalse(filter.suppresses(.up(CGKeyCode(kVK_ANSI_A)), at: 164.2))
        // Releasing the swallowed primary key is absorbed cleanly and finishes draining immediately
        XCTAssertTrue(filter.suppresses(.up(CleaningShortcut.defaultLock.key), at: 164.3))
        XCTAssertTrue(filter.isFinished(at: 164.3))
    }

    func testSphericalCapVolumeAndMacGlassLayout() {
        XCTAssertEqual(sphericalCapHeightFraction(0.0), 0.0, accuracy: 1e-6)
        XCTAssertEqual(sphericalCapHeightFraction(0.5), 0.5, accuracy: 1e-6)
        XCTAssertEqual(sphericalCapHeightFraction(1.0), 1.0, accuracy: 1e-6)
        for step in 1..<20 {
            let q = Double(step) / 20.0
            let z = sphericalCapHeightFraction(q)
            let reconstructed = z * z * (3.0 - 2.0 * z)
            XCTAssertEqual(reconstructed, q, accuracy: 1e-5)
        }

        // Exact 16-byte aligned MSL uniform stride (38 x float4 = 608 bytes)
        XCTAssertEqual(MemoryLayout<LiquidGlassUniforms>.stride, 608)
        XCTAssertEqual(MemoryLayout<LiquidGlassUniforms>.alignment, 16)

        let bounds = CGRect(origin: .zero, size: MacGlassLayout.nominalSize)

        let ready = MacGlassLayout.compute(mode: .readyMain(showsPermissionControls: false))
        XCTAssertTrue(bounds.contains(ready.slabRect))
        XCTAssertFalse(ready.lockSummaryRect.isEmpty)
        XCTAssertFalse(ready.primaryActionRect.isEmpty)
        XCTAssertFalse(ready.settingsButtonRect.isEmpty)
        XCTAssertFalse(ready.closeButtonRect.isEmpty)
        XCTAssertFalse(ready.lockSummaryRect.intersects(ready.primaryActionRect))
        XCTAssertFalse(ready.settingsButtonRect.intersects(ready.closeButtonRect))

        let settings = MacGlassLayout.compute(mode: .readySettings(showsLoginApproval: true))
        XCTAssertFalse(settings.backButtonRect.isEmpty)
        XCTAssertFalse(settings.lockCardRect.intersects(settings.shortcutCardRect))
        XCTAssertFalse(settings.shortcutCardRect.intersects(settings.autoStartCardRect))
        XCTAssertFalse(settings.lockKeyboardSwitchRect.intersects(settings.lockPointerSwitchRect))
        XCTAssertFalse(settings.loginSettingsPillRect.isEmpty)

        let lockedKb = MacGlassLayout.compute(mode: .locked(allowsPointerUnlock: true))
        XCTAssertEqual(lockedKb.dialOuterRadius * 2.0, 336.0, accuracy: 0.5)
        XCTAssertFalse(lockedKb.lockedActionRect.isEmpty)
        XCTAssertFalse(lockedKb.closeButtonRect.isEmpty)
        XCTAssertFalse(lockedKb.dialAreaRect.intersects(lockedKb.lockedActionRect))
        XCTAssertFalse(lockedKb.holdSectionRect.intersects(lockedKb.lockedActionRect))

        let lockedPtr = MacGlassLayout.compute(mode: .locked(allowsPointerUnlock: false))
        XCTAssertEqual(lockedPtr.dialOuterRadius * 2.0, 336.0, accuracy: 0.5)
        XCTAssertTrue(lockedPtr.lockedActionRect.isEmpty)
        XCTAssertTrue(lockedPtr.closeButtonRect.isEmpty)
        XCTAssertFalse(lockedPtr.dialAreaRect.intersects(lockedPtr.holdSectionRect))
    }

    private func shortcutDown(repeated: Bool = false) -> KeyboardInput {
        .down(CleaningShortcut.defaultLock.key, flags: CleaningShortcut.defaultLock.flags, repeated: repeated)
    }
}
