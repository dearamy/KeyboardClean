import AppKit
import KeyboardCleanCore
import ServiceManagement
import SwiftUI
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

    func testDisplayPickerKeepsDisplayAndTimerLabelsAnchored() throws {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }
        let controller = ScreenCareController(settingsStore: store, readLoginStatus: { .notRegistered })
        controller.setLanguage(.english)
        controller.selectDuration(.seconds30)
        let size = ScreenCareControlView.size
        let host = LayoutHost(ScreenCareControlView(controller: controller, onCloseWindow: {}), size: size)
        let builtin = DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        let longName = "Studio Reference Display with a deliberately very long external monitor name"
        let external = DisplayDescriptor(id: 2, name: longName, width: 2560, height: 1440, isMain: false)
        let bounds = CGRect(origin: .zero, size: size)
        let presets = CleaningDurationPreset.allCases.map { "home.timer.\($0.rawValue)" }
        let anchors = ["home.displayRow", "home.displayPicker", "home.displayLabel", "home.timerRow", "home.start"] + presets

        controller.refreshDisplays(using: [])
        let empty = try host.capture()
        let singleLineHeight = try empty.frame("home.displayText").height
        XCTAssertGreaterThan(singleLineHeight, 0)
        XCTAssertLessThanOrEqual(singleLineHeight, 16)

        func check(_ label: String, selectedTimer: CleaningDurationPreset = .seconds30) throws {
            let state = try host.capture()
            try state.assertStable(anchors, from: empty)
            for anchor in anchors { XCTAssertTrue(try bounds.contains(state.frame(anchor)), anchor) }
            XCTAssertEqual(try state.sample("home.displayPicker").value, label)
            let text = try state.sample("home.displayText")
            XCTAssertEqual(text.value, label)
            let labelFrame = try state.frame("home.displayLabel")
            XCTAssertTrue(try state.frame("home.displayPicker").contains(labelFrame))
            XCTAssertTrue(labelFrame.contains(text.frame))
            XCTAssertEqual(text.frame.height, singleLineHeight, accuracy: 0.5)
            for preset in CleaningDurationPreset.allCases {
                XCTAssertEqual(try state.sample("home.timer.\(preset.rawValue)").value,
                               preset == selectedTimer ? "selected" : nil)
            }
        }

        try check("Main Display")
        controller.refreshDisplays(using: [builtin])
        try check(builtin.name)
        controller.refreshDisplays(using: [external])
        try check(longName)
        controller.refreshDisplays(using: [builtin, external])
        try check("All Displays (2)")
        controller.selectedDisplayTarget = .single(displayID: external.id)
        try check(longName)
        controller.selectDuration(.manual)
        try check(longName, selectedTimer: .manual)
        controller.selectedDisplayTarget = .allDisplays
        try check("All Displays (2)", selectedTimer: .manual)
        controller.refreshDisplays(using: [])
        controller.selectDuration(.seconds30)
        try check("Main Display")
    }

    func testSettingsKeepTipsAndLanguagePillsAnchoredAcrossLoginStatesAndLanguages() throws {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }
        var loginStatus: SMAppService.Status = .notRegistered
        var loginWriteFails = false
        let controller = ScreenCareController(settingsStore: store, readLoginStatus: { loginStatus },
                                              writeLoginRegistration: { _ in
            if loginWriteFails { throw CocoaError(.fileWriteNoPermission) }
        })
        controller.isShowingSettings = true
        let size = ScreenCareControlView.size
        let host = LayoutHost(ScreenCareControlView(controller: controller, onCloseWindow: {}), size: size)
        let pills = AppLanguage.allCases.map { "settings.language.\($0.rawValue)" }
        let captions = ["settings.keyGuardCaption", "settings.appSwitchCaption", "settings.loginCaption"]
        let cards = ["settings.behaviorCard", "settings.startupCard", "settings.tipsCard"]
        let anchors = cards + pills + captions + ["settings.links"]
        controller.setLanguage(.system)
        let system = try host.capture()

        func check(_ layout: LayoutSnapshot, approval: Bool) throws {
            try layout.assertStable(anchors, from: system)
            XCTAssertEqual(try layout.sample("settings.language.system").value, controller.isChinese ? "跟随系统" : "Auto")
            let top = try layout.frame("settings.behaviorCard").minY
            let tips = try layout.frame("settings.tipsCard")
            let bottom = tips.maxY
            XCTAssertTrue(try tips.contains(layout.frame("settings.tipsText")))
            XCTAssertTrue(try tips.contains(layout.frame("settings.links")))
            XCTAssertGreaterThanOrEqual(top, 64)
            XCTAssertLessThanOrEqual(bottom, 522)
            XCTAssertLessThanOrEqual(bottom - top, 458)
            if approval {
                XCTAssertTrue(try layout.frame("settings.startupCard").contains(layout.frame("settings.loginLink")))
            } else {
                XCTAssertEqual(layout.count("settings.loginLink"), 0)
            }
            for name in captions {
                let slot = try layout.frame(name)
                let text = try layout.frame("\(name).text")
                XCTAssertEqual(slot.height, 28, accuracy: 0.5)
                XCTAssertTrue(slot.insetBy(dx: -0.5, dy: -0.5).contains(text), "\(name): \(slot) contains \(text)")
            }
        }

        try check(system, approval: false)
        for (language, errorMessage) in [
            (AppLanguage.english, "Could not update Login Items. Check System Settings › General › Login Items."),
            (.simplifiedChinese, "无法更新登录项，请在“系统设置 › 通用 › 登录项”中查看。")
        ] {
            controller.setLanguage(language)
            loginStatus = .enabled
            controller.refreshLoginStatus()
            XCTAssertTrue(controller.isLaunchAtLoginEnabled)
            let normal = try host.capture()
            try check(normal, approval: false)

            loginStatus = .requiresApproval
            controller.refreshLoginStatus()
            XCTAssertTrue(controller.needsLoginItemsApproval)
            XCTAssertFalse(controller.isLaunchAtLoginEnabled)
            let approval = try host.capture()
            try check(approval, approval: true)
            try approval.assertStable(["settings.support", "settings.privacy"], from: normal)

            loginWriteFails = true
            controller.setLaunchAtLogin(true)
            XCTAssertEqual(controller.loginFeedback, errorMessage)
            let errorWithLink = try host.capture()
            try check(errorWithLink, approval: true)
            try errorWithLink.assertStable(["settings.loginLink"], from: approval)
            let errorText = try errorWithLink.sample("settings.loginCaption.text")
            XCTAssertEqual(errorText.value, errorMessage)
            if language == .english {
                XCTAssertGreaterThan(errorText.frame.height, try normal.frame("settings.loginCaption.text").height)
            }

            loginStatus = .notRegistered
            controller.setLaunchAtLogin(true)
            XCTAssertEqual(controller.loginFeedback, errorMessage)
            let errorWithoutLink = try host.capture()
            try check(errorWithoutLink, approval: false)
            XCTAssertEqual(try errorWithoutLink.sample("settings.loginCaption.text").value, errorMessage)

            loginWriteFails = false
            controller.setLaunchAtLogin(false)
            XCTAssertNil(controller.loginFeedback)
            let cleared = try host.capture()
            try check(cleared, approval: false)
            try cleared.assertStable(["settings.loginCaption.text", "settings.support", "settings.privacy"], from: normal)
        }
    }

    func testHUDKeepsExitAndSwatchesAnchoredAcrossStatesAtBothViewportSizes() throws {
        let (store, suite) = makeIsolatedStore()
        defer { UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite) }
        var clock: TimeInterval = 100
        let controller = ScreenCareController(settingsStore: store, clock: { clock }, readLoginStatus: { .notRegistered })
        controller.refreshDisplays(using: [
            DisplayDescriptor(id: 1, name: "Built-in", width: 1512, height: 982, isMain: true)
        ])
        controller.selectDuration(.manual)
        controller.setForegroundKeyGuard(true)
        let swatches: [InspectionSurface] = [.pureBlack, .pureWhite, .neutralGray, .alignmentGrid,
                                             .pixelRed, .pixelGreen, .pixelBlue]
        let anchors = ["hud.panel", "hud.hide", "hud.exit", "hud.clock", "hud.subtitle"]
            + swatches.map { "hud.swatch.\($0.rawValue)" }

        for size in [CGSize(width: 440, height: 310), CGSize(width: 1280, height: 720)] {
            controller.setLanguage(.english)
            controller.selectSurface(.pureBlack)
            clock = 100
            let host = LayoutHost(ScreenCareOverlayView(controller: controller, showsHUD: true), size: size)
            var outcome: Result<Void, Error>?
            controller.onStartOverlay = { _ in
                // The real session exists during presentation. Keep this offscreen test unpresented,
                // so the controller never installs its AppKit key monitor or prevents display sleep.
                outcome = Result {
                    let before = try host.capture()
                    let panel = try before.sample("hud.panel")
                    XCTAssertEqual(panel.value, size.width == 440 ? "compact" : "wide")
                    XCTAssertEqual(panel.frame.maxY, size.height - 42, accuracy: 0.5)
                    XCTAssertTrue(CGRect(x: 16, y: 0, width: size.width - 32, height: size.height).contains(panel.frame))
                    XCTAssertEqual(try before.frame("hud.exit").height, 32, accuracy: 0.5)
                    XCTAssertGreaterThanOrEqual(try before.frame("hud.exit").width, 128)
                    XCTAssertEqual(try before.frame("hud.hide").size, CGSize(width: 30, height: 30))
                    for anchor in anchors.dropFirst() {
                        XCTAssertTrue(try panel.frame.contains(before.frame(anchor)), anchor)
                    }

                    @MainActor func check(surface: InspectionSurface, time: String, subtitle: String,
                               enabled: Bool = true) throws {
                        let state = try host.capture()
                        try state.assertStable(anchors, from: before)
                        XCTAssertEqual(state.count("hud.showHint"), 0)
                        XCTAssertEqual(try state.sample("hud.clock").value, time)
                        XCTAssertEqual(try state.sample("hud.subtitle").value, subtitle)
                        for anchor in ["hud.hide", "hud.exit"] {
                            XCTAssertEqual(try state.sample(anchor).isEnabled, enabled)
                        }
                        var previous: CGRect?
                        for swatch in swatches {
                            let sample = try state.sample("hud.swatch.\(swatch.rawValue)")
                            XCTAssertEqual(sample.isEnabled, enabled)
                            XCTAssertEqual(sample.value, swatch == surface ? "selected" : nil)
                            XCTAssertEqual(sample.frame.size, CGSize(width: 24, height: 24))
                            if let previous { XCTAssertLessThan(previous.maxX, sample.frame.minX) }
                            previous = sample.frame
                        }
                    }

                    for language in [AppLanguage.english, .simplifiedChinese] {
                        controller.setLanguage(language)
                        for surface in [InspectionSurface.pureBlack, .alignmentGrid, .pureWhite, .pixelRed] {
                            controller.selectSurface(surface)
                            try check(surface: surface, time: "0:00", subtitle: surface.title(isChinese: controller.isChinese))
                        }
                        let redTitle = InspectionSurface.pixelRed.title(isChinese: controller.isChinese)
                        host.setDisabled(true)
                        try check(surface: .pixelRed, time: "0:00", subtitle: redTitle, enabled: false)
                        host.setDisabled(false)
                        controller.setControlsVisible(false)
                        let hidden = try host.capture()
                        for anchor in anchors { XCTAssertEqual(hidden.count(anchor), 0, anchor) }
                        XCTAssertEqual(hidden.count("hud.showHint"), 1)
                        controller.setControlsVisible(true)
                        try check(surface: .pixelRed, time: "0:00", subtitle: redTitle)
                    }

                    controller.setLanguage(.english)
                    clock += 8
                    XCTAssertTrue(controller.handleLocalKeyDown(keyCode: 0, modifierFlags: [], charactersIgnoringModifiers: "a"))
                    try check(surface: .pixelRed, time: "0:08", subtitle: "1 key ignored")
                    clock += 612
                    for _ in 1..<999 {
                        XCTAssertTrue(controller.handleLocalKeyDown(keyCode: 0, modifierFlags: [], charactersIgnoringModifiers: "a"))
                    }
                    try check(surface: .pixelRed, time: "10:20", subtitle: "999 keys ignored")
                    controller.setLanguage(.simplifiedChinese)
                    try check(surface: .pixelRed, time: "10:20", subtitle: "已忽略 999 次前台按键")

                    let otherDisplay = LayoutHost(ScreenCareOverlayView(controller: controller, showsHUD: false), size: size)
                    let withoutHUD = try otherDisplay.capture()
                    for anchor in anchors + ["hud.showHint"] { XCTAssertEqual(withoutHUD.count(anchor), 0, anchor) }
                }
                return false
            }
            controller.startCleaning()
            controller.onStartOverlay = nil
            try XCTUnwrap(outcome).get()
            XCTAssertNil(controller.activeSession)
        }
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

private struct LayoutSnapshot {
    let frames: LayoutProbe.Value

    func sample(_ name: String, file: StaticString = #filePath, line: UInt = #line) throws -> LayoutProbe.Sample {
        let matches = frames[name] ?? []
        XCTAssertEqual(matches.count, 1, "Expected one active \(name): \(matches)", file: file, line: line)
        return try XCTUnwrap(matches.first, file: file, line: line)
    }

    func frame(_ name: String, file: StaticString = #filePath, line: UInt = #line) throws -> CGRect {
        try sample(name, file: file, line: line).frame
    }

    func count(_ name: String) -> Int { frames[name]?.count ?? 0 }

    func assertStable(_ names: [String], from baseline: Self,
                      file: StaticString = #filePath, line: UInt = #line) throws {
        for name in names {
            let before = try baseline.frame(name, file: file, line: line)
            let after = try frame(name, file: file, line: line)
            for (lhs, rhs) in [(before.minX, after.minX), (before.minY, after.minY),
                               (before.width, after.width), (before.height, after.height)] {
                XCTAssertEqual(lhs, rhs, accuracy: 0.5, "\(name): \(before) → \(after)", file: file, line: line)
            }
        }
    }
}

@MainActor
private final class LayoutHost {
    private final class State: ObservableObject {
        @Published var disabled = false
        var frames: LayoutProbe.Value = [:]
    }

    private struct Root<Content: View>: View {
        var content: Content
        var size: CGSize
        @ObservedObject var state: State

        var body: some View {
            content
                .frame(width: size.width, height: size.height)
                .disabled(state.disabled)
                .coordinateSpace(name: LayoutProbe.coordinateSpace)
                .environment(\.reportsLayout, true)
                .transaction { $0.disablesAnimations = true }
                .onPreferenceChange(LayoutProbe.self) { state.frames = $0 }
        }
    }

    private let state = State()
    private let host: NSHostingView<AnyView>

    init(_ view: some View, size: CGSize) {
        _ = NSApplication.shared
        host = NSHostingView(rootView: AnyView(Root(content: view, size: size, state: state)))
        host.frame.size = size
    }

    func capture() throws -> LayoutSnapshot {
        host.layoutSubtreeIfNeeded()
        // A minimal display pass flushes preferences without inspecting rendered pixels.
        let rect = CGRect(x: 0, y: 0, width: 1, height: 1)
        let backing = try XCTUnwrap(host.bitmapImageRepForCachingDisplay(in: rect))
        host.cacheDisplay(in: rect, to: backing)
        return LayoutSnapshot(frames: state.frames)
    }

    func setDisabled(_ disabled: Bool) {
        state.disabled = disabled
    }
}
