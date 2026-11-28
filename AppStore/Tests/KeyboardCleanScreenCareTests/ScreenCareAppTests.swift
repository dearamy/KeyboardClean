import AppKit
import KeyboardCleanCore
import XCTest
@testable import KeyboardCleanScreenCare

@MainActor
final class ScreenCareAppTests: XCTestCase {
    private func makeIsolatedStore() -> (ScreenCareSettingsStore, String) {
        let suite = "com.dearamy.KeyboardCleanScreenCareTests.\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        defaults.removePersistentDomain(forName: suite)
        return (ScreenCareSettingsStore(defaults: defaults), suite)
    }

    func testStartCleaningPresentsSelectedDisplaysAndExpiresOnDeadline() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 1000.0
        let controller = ScreenCareController(settingsStore: store, clock: { now }, isAppActive: { true })
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true),
            DisplayDescriptor(id: 2, name: "Studio", width: 2560, height: 1440, isMain: false)
        ])

        var presentedIDs: [UInt32] = []
        var reopenFlags: [Bool] = []
        controller.onStartOverlay = { presentedIDs = $0 }
        controller.onEndOverlay = { reopenFlags.append($0) }

        controller.selectDuration(.seconds30)
        controller.selectSurface(.pureWhite)
        controller.startCleaning()

        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(presentedIDs, [1, 2])
        XCTAssertEqual(controller.activeSession?.surface, .pureWhite)

        now = 1029.5
        controller.tick()
        XCTAssertTrue(controller.isCleaning)

        now = 1030.0
        controller.tick()
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [true])
        XCTAssertEqual(controller.completedSessionsCount, 1)
        XCTAssertNotNil(controller.lastCleanedDate)
    }

    func testForegroundKeyGuardAbsorbsTypingExitsOnEscapeAndPassesThroughCommandQ() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        let controller = ScreenCareController(settingsStore: store, clock: { 100.0 })
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])
        controller.startCleaning()

        // Regular key is absorbed and counted
        XCTAssertTrue(controller.handleLocalKeyDown(keyCode: 0, modifierFlags: [], charactersIgnoringModifiers: "a"))
        XCTAssertEqual(controller.activeSession?.absorbedKeyCount, 1)
        XCTAssertTrue(controller.isCleaning)

        // Cmd+Q passes through
        XCTAssertFalse(controller.handleLocalKeyDown(keyCode: 12, modifierFlags: [.command], charactersIgnoringModifiers: "q"))
        XCTAssertTrue(controller.isCleaning)

        // Escape exits immediately
        XCTAssertTrue(controller.handleLocalKeyDown(
            keyCode: ForegroundKeyGuard.escapeKeyCode,
            modifierFlags: [],
            charactersIgnoringModifiers: nil
        ))
        XCTAssertFalse(controller.isCleaning)
    }

    func testResignActiveAndSystemSessionChangeEndWithoutStealingFocus() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        let controller = ScreenCareController(settingsStore: store, clock: { 200.0 })
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        var reopenFlags: [Bool] = []
        controller.onEndOverlay = { reopenFlags.append($0) }

        controller.setEndOnAppSwitch(true)
        controller.startCleaning()
        controller.handleApplicationDidResignActive()
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [false])

        controller.setEndOnAppSwitch(false)
        controller.startCleaning()
        controller.handleApplicationDidResignActive()
        XCTAssertTrue(controller.isCleaning)

        // System sleep / fast user switch always ends cleaning without re-activating
        controller.handleSystemSessionChange()
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [false, false])
    }

    func testDisconnectingTargetedSingleOrMultiDisplayEndsCleaningSession() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        let builtIn = DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        let external = DisplayDescriptor(id: 2, name: "Studio", width: 2560, height: 1440, isMain: false)

        let controller = ScreenCareController(settingsStore: store, clock: { 400.0 })
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }

        var reopenFlags: [Bool] = []
        controller.onEndOverlay = { reopenFlags.append($0) }

        // Case 1: Single external display targeted, then unplugged -> ends session cleanly
        controller.refreshDisplays(using: [builtIn, external])
        controller.selectedDisplayTarget = .single(displayID: 2)
        controller.startCleaning()
        XCTAssertTrue(controller.isCleaning)

        controller.refreshDisplays(using: [builtIn])
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(controller.selectedDisplayTarget, .allDisplays)
        XCTAssertEqual(reopenFlags, [false])

        // Case 2: All displays targeted, then one display unplugged -> ends session cleanly
        controller.refreshDisplays(using: [builtIn, external])
        controller.selectedDisplayTarget = .allDisplays
        controller.startCleaning()
        XCTAssertTrue(controller.isCleaning)

        controller.refreshDisplays(using: [builtIn])
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [false, false])

        // Case 3: Display resolution or arrangement changes while cleaning -> ends session cleanly
        let externalResized = DisplayDescriptor(id: 2, name: "Studio", width: 1920, height: 1080, isMain: false)
        controller.refreshDisplays(using: [builtIn, external])
        controller.startCleaning()
        XCTAssertTrue(controller.isCleaning)

        controller.refreshDisplays(using: [builtIn, externalResized])
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [false, false, false])

        // Case 4: Same IDs/sizes but OS reports screen-parameter arrangement change -> ends cleanly
        controller.refreshDisplays(using: [builtIn, external])
        controller.startCleaning()
        XCTAssertTrue(controller.isCleaning)

        controller.refreshDisplays(using: [builtIn, external], geometryChanged: true)
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [false, false, false, false])
    }

    func testBackgroundTimeoutEndsWithoutReopeningOrActivatingWindow() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 500.0
        var active = true
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { active }
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }

        var reopenFlags: [Bool] = []
        controller.onEndOverlay = { reopenFlags.append($0) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        controller.setEndOnAppSwitch(false)
        controller.selectDuration(.seconds30)
        controller.startCleaning()

        // User switches away while End When Switching Apps is disabled; timer expires in background
        active = false
        controller.handleApplicationDidResignActive()
        XCTAssertTrue(controller.isCleaning)

        now = 530.0
        controller.tick()
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [false])
    }

    func testControlsVisibilityAndSurfaceSwitchingDuringSession() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        let controller = ScreenCareController(settingsStore: store, clock: { 300.0 })
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])
        controller.startCleaning()

        XCTAssertEqual(controller.activeSession?.controlsVisible, true)
        controller.toggleControlsVisible()
        XCTAssertEqual(controller.activeSession?.controlsVisible, false)
        controller.setControlsVisible(true)
        XCTAssertEqual(controller.activeSession?.controlsVisible, true)

        controller.selectSurface(.pixelRed)
        XCTAssertEqual(controller.activeSession?.surface, .pixelRed)
        XCTAssertEqual(controller.selectedSurface, .pixelRed)
    }
}
