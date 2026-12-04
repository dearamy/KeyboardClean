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
        controller.onStartOverlay = {
            presentedIDs = $0
            return true
        }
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

    func testManualSessionSchedulesZeroTimers() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 100.0
        let scheduler = MockExpirationScheduler()
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { true },
            scheduleExpirationTimer: scheduler.schedule
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        controller.selectDuration(.manual)
        controller.startCleaning()

        XCTAssertTrue(controller.isCleaning)
        XCTAssertTrue(scheduler.entries.isEmpty)
        XCTAssertFalse(controller.hasActiveExpirationTimer)
        XCTAssertTrue(controller.hasDisplayAwakeActivity)
        XCTAssertTrue(controller.hasLocalKeyMonitor)

        now = 999.0
        controller.tick()
        XCTAssertTrue(controller.isCleaning)
        XCTAssertTrue(scheduler.entries.isEmpty)

        controller.endCleaning(completed: false, reopenControlWindow: false)
        XCTAssertFalse(controller.hasDisplayAwakeActivity)
        XCTAssertFalse(controller.hasLocalKeyMonitor)
        XCTAssertFalse(controller.hasActiveExpirationTimer)
    }

    func testTimedSessionSchedulesExactDeadlineAndManualTickDoesNotReschedule() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 1000.0
        let scheduler = MockExpirationScheduler()
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { true },
            scheduleExpirationTimer: scheduler.schedule
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        var reopenFlags: [Bool] = []
        controller.onEndOverlay = { reopenFlags.append($0) }

        controller.selectDuration(.seconds30)
        controller.startCleaning()

        XCTAssertEqual(scheduler.entries.count, 1)
        XCTAssertEqual(scheduler.entries[0].delay, 30.0, accuracy: 0.0001)
        XCTAssertEqual(scheduler.entries[0].cancelCount, 0)
        XCTAssertTrue(controller.hasActiveExpirationTimer)

        // Manual tick before deadline neither expires nor reschedules
        now = 1015.0
        controller.tick()
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(scheduler.entries.count, 1)
        XCTAssertEqual(scheduler.entries[0].cancelCount, 0)

        now = 1030.0
        scheduler.fire(at: 0)
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [true])
        XCTAssertEqual(controller.completedSessionsCount, 1)
        XCTAssertEqual(scheduler.entries[0].cancelCount, 1)
        XCTAssertFalse(controller.hasActiveExpirationTimer)
        XCTAssertFalse(controller.hasDisplayAwakeActivity)
        XCTAssertFalse(controller.hasLocalKeyMonitor)
    }

    func testEarlyTimerFireClearsOldHandleReschedulesClampsTinyDelayAndIgnoresDuplicateFire() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 1000.0
        let scheduler = MockExpirationScheduler()
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { true },
            scheduleExpirationTimer: scheduler.schedule
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        var reopenFlags: [Bool] = []
        controller.onEndOverlay = { reopenFlags.append($0) }

        controller.selectDuration(.seconds30)
        controller.startCleaning()
        XCTAssertEqual(scheduler.entries.count, 1)

        // Early fire 0.5s before deadline clears old handle and reschedules remaining 0.5s
        now = 1029.5
        scheduler.fire(at: 0)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(scheduler.entries[0].cancelCount, 1)
        XCTAssertEqual(scheduler.entries.count, 2)
        XCTAssertEqual(scheduler.entries[1].delay, 0.5, accuracy: 0.0001)
        XCTAssertEqual(scheduler.entries[1].cancelCount, 0)

        // Duplicate fire of already-superseded timer 0 is a no-op
        now = 1029.6
        scheduler.fire(at: 0)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(scheduler.entries.count, 2)
        XCTAssertEqual(scheduler.entries[1].cancelCount, 0)

        // Early fire with tiny positive remaining time clamps to minimumTimerInterval
        now = 1029.999
        scheduler.fire(at: 1)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(scheduler.entries[1].cancelCount, 1)
        XCTAssertEqual(scheduler.entries.count, 3)
        XCTAssertEqual(scheduler.entries[2].delay, ScreenCareController.minimumTimerInterval, accuracy: 0.0001)
        XCTAssertEqual(scheduler.entries[2].cancelCount, 0)

        // Even after deadline, duplicate fire of superseded timer 0 cannot end the session
        now = 1030.5
        scheduler.fire(at: 0)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(scheduler.entries[2].cancelCount, 0)

        // Active timer 2 expires the session cleanly
        scheduler.fire(at: 2)
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [true])
        XCTAssertEqual(controller.completedSessionsCount, 1)
        XCTAssertEqual(scheduler.entries[2].cancelCount, 1)
    }

    func testStaleTimerCallbacksCannotEndNewSessionAfterSameTimestampRestartInterruptionOrFailure() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 1000.0
        let scheduler = MockExpirationScheduler()
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { true },
            scheduleExpirationTimer: scheduler.schedule
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        var allowPresentation = true
        controller.onStartOverlay = { _ in allowPresentation }

        // 1. Same startedAt timestamp restart
        controller.selectDuration(.seconds30)
        controller.startCleaning()
        let firstGeneration = controller.sessionGeneration
        controller.endCleaning(completed: false, reopenControlWindow: false)

        controller.selectDuration(.minute1)
        controller.startCleaning()
        XCTAssertNotEqual(controller.sessionGeneration, firstGeneration)
        XCTAssertEqual(controller.activeSession?.startedAt, 1000.0)
        XCTAssertEqual(scheduler.entries.count, 2)

        now = 1030.0
        scheduler.fire(at: 0)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(controller.completedSessionsCount, 0)
        XCTAssertEqual(scheduler.entries[1].cancelCount, 0)

        // 2. Interruption (sleep/session change) then restart
        controller.handleSystemSessionChange()
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(scheduler.entries[1].cancelCount, 1)
        XCTAssertEqual(controller.completedSessionsCount, 1)

        controller.selectDuration(.minute1)
        controller.startCleaning()
        XCTAssertEqual(scheduler.entries.count, 3)

        now = 1060.0
        scheduler.fire(at: 1)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(controller.completedSessionsCount, 1)
        XCTAssertEqual(scheduler.entries[2].cancelCount, 0)

        // 3. Failed start then restart
        controller.endCleaning(completed: false, reopenControlWindow: false)
        XCTAssertEqual(controller.completedSessionsCount, 2)
        let beforeFailureGeneration = controller.sessionGeneration
        allowPresentation = false
        controller.startCleaning()
        XCTAssertFalse(controller.isCleaning)
        XCTAssertNotEqual(controller.sessionGeneration, beforeFailureGeneration)
        XCTAssertEqual(scheduler.entries.count, 3)
        XCTAssertEqual(controller.completedSessionsCount, 2)

        allowPresentation = true
        controller.selectDuration(.seconds30)
        controller.startCleaning()
        XCTAssertEqual(scheduler.entries.count, 4)

        now = 1090.0
        scheduler.fire(at: 2)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(scheduler.entries[3].cancelCount, 0)
        XCTAssertEqual(controller.completedSessionsCount, 2)

        scheduler.fire(at: 3)
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(scheduler.entries[3].cancelCount, 1)
        XCTAssertEqual(controller.completedSessionsCount, 3)
    }

    func testScheduledExpirationRespectsForegroundAndBackgroundAppActivity() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 500.0
        var active = true
        let scheduler = MockExpirationScheduler()
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { active },
            scheduleExpirationTimer: scheduler.schedule
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        var reopenFlags: [Bool] = []
        controller.onEndOverlay = { reopenFlags.append($0) }

        // Foreground expiration reopens control window
        controller.selectDuration(.seconds30)
        controller.startCleaning()
        now = 530.0
        scheduler.fire(at: 0)
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [true])
        XCTAssertEqual(controller.completedSessionsCount, 1)

        // Background expiration does not reopen or steal focus
        controller.setEndOnAppSwitch(false)
        controller.startCleaning()
        active = false
        controller.handleApplicationDidResignActive()
        XCTAssertTrue(controller.isCleaning)

        now = 560.0
        scheduler.fire(at: 1)
        XCTAssertFalse(controller.isCleaning)
        XCTAssertEqual(reopenFlags, [true, false])
        XCTAssertEqual(controller.completedSessionsCount, 2)
    }

    func testFailedOverlayStartCleansUpResourcesWithoutCountingOrReopeningEvenAfterFiveSeconds() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 2000.0
        let scheduler = MockExpirationScheduler()
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { true },
            scheduleExpirationTimer: scheduler.schedule
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        var endCalls: [Bool] = []
        controller.onEndOverlay = { endCalls.append($0) }
        controller.onStartOverlay = { _ in
            now = 2008.0 // More than 5s elapsed inside failed presenter
            return false
        }

        controller.isShowingSettings = true
        let generationBefore = controller.sessionGeneration
        controller.selectDuration(.seconds30)
        controller.startCleaning()

        XCTAssertFalse(controller.isCleaning)
        XCTAssertNil(controller.activeSession)
        XCTAssertNotEqual(controller.sessionGeneration, generationBefore)
        XCTAssertTrue(endCalls.isEmpty)
        XCTAssertEqual(controller.completedSessionsCount, 0)
        XCTAssertNil(controller.lastCleanedDate)
        XCTAssertTrue(scheduler.entries.isEmpty)
        XCTAssertFalse(controller.hasActiveExpirationTimer)
        XCTAssertFalse(controller.hasLocalKeyMonitor)
        XCTAssertFalse(controller.hasDisplayAwakeActivity)
        XCTAssertTrue(controller.isShowingSettings)
    }

    func testSynchronousReentrancyInsidePresenterDoesNotCorruptEndedOrReplacementSession() {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }

        var now: TimeInterval = 3000.0
        let scheduler = MockExpirationScheduler()
        let controller = ScreenCareController(
            settingsStore: store,
            clock: { now },
            isAppActive: { true },
            scheduleExpirationTimer: scheduler.schedule
        )
        defer { controller.endCleaning(completed: false, reopenControlWindow: false) }
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])

        // A slow start can be interrupted before any usable overlay appears.
        var reopenRequests: [Bool] = []
        controller.onEndOverlay = { reopenRequests.append($0) }
        controller.onStartOverlay = { [weak controller] _ in
            now += 6
            controller?.endCleaning()
            return true
        }
        controller.selectDuration(.seconds30)
        controller.startCleaning()

        XCTAssertFalse(controller.isCleaning)
        XCTAssertTrue(scheduler.entries.isEmpty)
        XCTAssertFalse(controller.hasActiveExpirationTimer)
        XCTAssertFalse(controller.hasLocalKeyMonitor)
        XCTAssertFalse(controller.hasDisplayAwakeActivity)
        XCTAssertEqual(controller.completedSessionsCount, 0)
        XCTAssertEqual(reopenRequests, [false])

        // Case B: Presenter ends Session A and immediately starts Session B, then outer returns false
        var invocationCount = 0
        controller.onStartOverlay = { [weak controller] _ in
            invocationCount += 1
            if invocationCount == 1 {
                controller?.endCleaning(completed: false, reopenControlWindow: false)
                controller?.selectSurface(.pureWhite)
                controller?.selectDuration(.minute1)
                controller?.startCleaning()
                return false
            }
            return true
        }
        controller.selectSurface(.pureBlack)
        controller.selectDuration(.seconds30)
        controller.startCleaning()

        XCTAssertEqual(invocationCount, 2)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(controller.activeSession?.surface, .pureWhite)
        XCTAssertEqual(controller.activeSession?.durationPreset, .minute1)
        XCTAssertEqual(scheduler.entries.count, 1)
        XCTAssertEqual(scheduler.entries[0].delay, 60.0, accuracy: 0.0001)
        XCTAssertEqual(scheduler.entries[0].cancelCount, 0)
        XCTAssertTrue(controller.hasActiveExpirationTimer)
        XCTAssertTrue(controller.hasLocalKeyMonitor)
        XCTAssertTrue(controller.hasDisplayAwakeActivity)
        XCTAssertEqual(controller.completedSessionsCount, 0)

        controller.endCleaning(completed: false, reopenControlWindow: false)

        // Case C: Presenter ends Session A and starts Session B, then outer returns true
        invocationCount = 0
        controller.onStartOverlay = { [weak controller] _ in
            invocationCount += 1
            if invocationCount == 1 {
                controller?.endCleaning(completed: false, reopenControlWindow: false)
                controller?.selectSurface(.neutralGray)
                controller?.selectDuration(.seconds30)
                controller?.startCleaning()
                return true
            }
            return true
        }
        now = 3100.0
        controller.selectSurface(.pureBlack)
        controller.selectDuration(.minutes2)
        controller.startCleaning()

        XCTAssertEqual(invocationCount, 2)
        XCTAssertTrue(controller.isCleaning)
        XCTAssertEqual(controller.activeSession?.surface, .neutralGray)
        XCTAssertEqual(controller.activeSession?.durationPreset, .seconds30)
        XCTAssertEqual(scheduler.entries.count, 2)
        XCTAssertEqual(scheduler.entries[1].delay, 30.0, accuracy: 0.0001)
        XCTAssertEqual(scheduler.entries[1].cancelCount, 0)
        XCTAssertEqual(controller.completedSessionsCount, 0)
    }

    func testOverlayScreenMatchingCoversExactEmptyPartialMissingAndDuplicates() {
        let live: [(id: UInt32?, screen: String)] = [
            (id: 1, screen: "Built-in"),
            (id: 2, screen: "Studio")
        ]

        // Exact full match and single-screen match
        XCTAssertEqual(matchOverlayScreens(for: [1, 2], in: live), ["Built-in", "Studio"])
        XCTAssertEqual(matchOverlayScreens(for: [2], in: live), ["Studio"])

        // Empty requested IDs, empty live screens, missing IDs, nil live IDs
        let emptyLive: [(id: UInt32?, screen: String)] = []
        let nilIDLive: [(id: UInt32?, screen: String)] = [(id: nil, screen: "Unknown")]
        XCTAssertNil(matchOverlayScreens(for: [], in: live))
        XCTAssertNil(matchOverlayScreens(for: [1], in: emptyLive))
        XCTAssertNil(matchOverlayScreens(for: [3], in: live))
        XCTAssertNil(matchOverlayScreens(for: [1], in: nilIDLive))

        // Partial missing must fail without falling back to partial set
        XCTAssertNil(matchOverlayScreens(for: [1, 3], in: live))

        // Duplicate requested IDs are deduplicated 1-to-1 preserving first occurrence order
        XCTAssertEqual(matchOverlayScreens(for: [2, 1, 2], in: live), ["Studio", "Built-in"])

        // Mirrored/duplicate live screen IDs map 1-to-1 and never fool partial-missing checks
        let mirrored: [(id: UInt32?, screen: String)] = [
            (id: 1, screen: "MirrorA"),
            (id: 1, screen: "MirrorB"),
            (id: 2, screen: "Studio")
        ]
        XCTAssertEqual(matchOverlayScreens(for: [1, 2], in: mirrored), ["MirrorA", "Studio"])

        let mirroredMissingSecond: [(id: UInt32?, screen: String)] = [
            (id: 1, screen: "MirrorA"),
            (id: 1, screen: "MirrorB")
        ]
        XCTAssertNil(matchOverlayScreens(for: [1, 2], in: mirroredMissingSecond))
    }

    func testFloatingHUDCadenceAllFourCombinations() {
        let timed = ScreenCareSession(surface: .pureBlack, durationPreset: .seconds30, startedAt: 100.0)
        let manual = ScreenCareSession(surface: .pureBlack, durationPreset: .manual, startedAt: 100.0)

        XCTAssertEqual(ScreenCareHUDCadence.resolved(for: timed, reduceMotion: false), .animated)
        XCTAssertEqual(ScreenCareHUDCadence.resolved(for: timed, reduceMotion: true), .oneHertz)
        XCTAssertEqual(ScreenCareHUDCadence.resolved(for: manual, reduceMotion: false), .oneHertz)
        XCTAssertEqual(ScreenCareHUDCadence.resolved(for: manual, reduceMotion: true), .oneHertz)
    }

    func testSupportAndPrivacyURLsPointToDedicatedScreenCarePages() {
        XCTAssertEqual(
            ScreenCareControlView.supportURL.absoluteString,
            "https://dearamy.github.io/KeyboardClean/screen-care-support.html"
        )
        XCTAssertEqual(
            ScreenCareControlView.privacyURL.absoluteString,
            "https://dearamy.github.io/KeyboardClean/privacy.html"
        )
    }
}

private final class MockExpirationScheduler {
    struct Entry {
        let delay: TimeInterval
        let fire: @MainActor () -> Void
        var cancelCount = 0
    }

    private(set) var entries: [Entry] = []

    func schedule(
        delay: TimeInterval,
        fire: @escaping @MainActor () -> Void
    ) -> ScreenCareController.ExpirationTimerCancel {
        let index = entries.count
        entries.append(Entry(delay: delay, fire: fire))
        return { [weak self] in
            self?.entries[index].cancelCount += 1
        }
    }

    @MainActor
    func fire(at index: Int) {
        entries[index].fire()
    }
}
