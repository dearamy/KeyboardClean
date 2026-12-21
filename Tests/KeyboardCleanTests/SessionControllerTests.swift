import AppKit
import Carbon.HIToolbox
import CoreGraphics
import ServiceManagement
import SwiftUI
import XCTest
@testable import KeyboardClean

@MainActor
final class SessionControllerTests: XCTestCase {
    func testTrackpadSettingsFitPanelWithConcurrentDiagnostics() throws {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setMiddleClick(true)
        controller.setTapDrag(true)
        controller.openSettings()
        controller.showingTrackpadSettings = true
        let host = LayoutHost(CleaningView(controller: controller), size: CleaningView.size)
        let initial = try host.capture()
        let anchors = ["trackpad.content", "trackpad.tapWindow", "trackpad.dragTest", "trackpad.footer"]
        let content = try initial.frame("trackpad.content")
        XCTAssertGreaterThan(content.height, 0)
        XCTAssertLessThanOrEqual(content.height, 396)
        XCTAssertLessThanOrEqual(content.maxY, 462)
        XCTAssertEqual(initial.count("trackpad.permissionLink"), 0)

        for (issue, middleUnavailable) in [
            (InputAccess.TapDragIssue.systemDragging, false), (.systemDragging, true),
            (.tapToClickOff, true), (.access, true)
        ] {
            harness.tapDragIssue = issue == .access ? nil : issue
            harness.hasAccess = issue != .access
            harness.trackpad.available = !middleUnavailable
            controller.refreshTrackpad()
            XCTAssertEqual(controller.tapDragIssue, issue)
            XCTAssertEqual(controller.middleClickUnavailable, middleUnavailable)
            let changed = try host.capture()
            try changed.assertStable(anchors, from: initial)
            XCTAssertEqual(changed.count("trackpad.permissionLink"), middleUnavailable ? 1 : 0)
            XCTAssertEqual(changed.count("trackpad.draggingLink"), issue == .systemDragging ? 1 : 0)
            XCTAssertEqual(changed.count("trackpad.tapToClickLink"), issue == .tapToClickOff ? 1 : 0)
        }

        controller.setMiddleClick(false)
        let dragOnly = try host.capture()
        try dragOnly.assertStable(anchors, from: initial)
        XCTAssertEqual(dragOnly.count("trackpad.permissionLink"), 1)
        controller.setTapDrag(false)
        let disabled = try host.capture()
        try disabled.assertStable(anchors, from: initial)
        XCTAssertFalse(try disabled.sample("trackpad.tapWindow").isEnabled)
        XCTAssertEqual(disabled.count("trackpad.permissionLink"), 0)
    }

    func testReadyAndGeneralSettingsKeepAdjacentControlsInPlace() throws {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.store.saveShortcut(CleaningShortcut(key: CGKeyCode(kVK_Space), flags: CleaningShortcut.allowedModifierMask))
        let controller = harness.controller
        let host = LayoutHost(CleaningView(controller: controller), size: CleaningView.size)
        let ready = try host.capture()
        XCTAssertEqual(try ready.sample("ready.start").value, "Start Cleaning")
        controller.setLockKeyboard(false)
        let pointer = try host.capture()
        try pointer.assertStable(["ready.summary", "ready.start", "ready.status", "ready.footer"], from: ready)
        XCTAssertEqual(try pointer.sample("ready.start").value, "Lock Pointer Only")
        XCTAssertEqual(try pointer.sample("ready.status").value,
                       "Shortcut locks the keyboard too. Use Lock Pointer Only to keep typing.")

        controller.openSettings()
        let settings = try host.capture()
        let anchors = ["settings.recordingWell", "settings.change", "settings.reset",
                       "settings.content", "settings.loginCard", "settings.loginCaption"]
        XCTAssertTrue(try settings.sample("settings.reset").isEnabled)
        XCTAssertEqual(try settings.sample("settings.change").value, "Change")
        XCTAssertEqual(settings.count("settings.loginLink"), 0)
        controller.beginShortcutRecording()
        let recording = try host.capture()
        try recording.assertStable(anchors, from: settings)
        XCTAssertFalse(try recording.sample("settings.reset").isEnabled)
        XCTAssertEqual(try recording.sample("settings.change").value, "Cancel")
        controller.updateRecordingModifiers(.maskCommand)
        try host.capture().assertStable(anchors, from: settings)
        controller.cancelShortcutRecording(feedback: "That shortcut is already in use by another app.", isError: true)
        XCTAssertTrue(controller.shortcutFeedbackIsError)
        let cancelled = try host.capture()
        try cancelled.assertStable(anchors, from: settings)
        XCTAssertTrue(try cancelled.sample("settings.reset").isEnabled)
        controller.resetShortcutToDefault()
        let reset = try host.capture()
        try reset.assertStable(anchors, from: settings)
        XCTAssertFalse(try reset.sample("settings.reset").isEnabled)

        func checkLoginCaption(_ layout: LayoutSnapshot) throws {
            try layout.assertStable(anchors, from: settings)
            let caption = try layout.frame("settings.loginCaption")
            let text = try layout.sample("settings.loginText")
            XCTAssertEqual(caption.height, 28, accuracy: 0.5)
            XCTAssertLessThanOrEqual(text.frame.maxY, caption.maxY + 0.5)
            let card = try layout.frame("settings.loginCard")
            let content = try layout.frame("settings.content")
            XCTAssertTrue(content.contains(card))
            XCTAssertLessThanOrEqual(content.height, 396)
            XCTAssertLessThanOrEqual(card.maxY, 462)
            if let feedback = controller.loginFeedback {
                XCTAssertEqual(text.value, feedback)
            }
        }

        harness.loginStatus = .requiresApproval
        controller.setLaunchAtLogin(true)
        XCTAssertTrue(controller.isLaunchAtLoginEnabled)
        let approval = try host.capture()
        try checkLoginCaption(approval)
        let link = try approval.frame("settings.loginLink")
        XCTAssertTrue(try approval.frame("settings.loginCard").contains(link))

        harness.loginWriteFails = true
        controller.setLaunchAtLogin(false)
        XCTAssertEqual(controller.loginFeedback,
                       "The login setting couldn’t be changed. Move KeyboardClean to Applications and try again.")
        let error = try host.capture()
        try checkLoginCaption(error)
        try error.assertStable(["settings.loginLink"], from: approval)
        XCTAssertGreaterThan(try error.frame("settings.loginText").height,
                             try settings.frame("settings.loginText").height)

        harness.loginStatus = .notRegistered
        controller.refreshLoginStatus()
        let errorWithoutApproval = try host.capture()
        try checkLoginCaption(errorWithoutApproval)
        XCTAssertFalse(controller.isLaunchAtLoginEnabled)
        XCTAssertEqual(errorWithoutApproval.count("settings.loginLink"), 0)
        harness.loginWriteFails = false
        controller.setLaunchAtLogin(false)
        XCTAssertNil(controller.loginFeedback)
        try checkLoginCaption(host.capture())
    }

    func testPermissionRetriesKeepCardAndActionsAnchoredUntilReady() throws {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        let host = LayoutHost(CleaningView(controller: controller), size: CleaningView.size)
        let ready = try host.capture()
        let anchors = ["permission.card", "permission.open", "permission.finder", "permission.retry"]
        var initialAccess: LayoutSnapshot?
        for notice in [SessionController.Notice.accessRequired, .tapUnavailable] {
            harness.hasAccess = notice != .accessRequired
            harness.tapInstallable = false
            controller.showNotice(notice)
            let initial = try host.capture()
            if let initialAccess { try initial.assertStable(anchors, from: initialAccess) }
            initialAccess = initial
            XCTAssertEqual(initial.count("permission.timestamp"), 0)
            XCTAssertEqual(initial.count("ready.start"), 0)

            controller.checkPermissionAgain()
            XCTAssertEqual(controller.notice, notice)
            XCTAssertNotNil(controller.permissionCheck)
            let denied = try host.capture()
            try denied.assertStable(anchors, from: initial)
            XCTAssertTrue(try denied.frame("permission.card").contains(denied.frame("permission.timestamp")))
        }
        harness.secureInput = true
        controller.checkPermissionAgain()
        XCTAssertEqual(controller.notice, .secureInput)
        let secureInput = try host.capture()
        try secureInput.assertStable(["ready.summary", "ready.start", "ready.status", "ready.footer"], from: ready)
        harness.secureInput = false
        harness.tapInstallable = true
        controller.checkPermissionAgain()
        XCTAssertEqual(controller.display, .ready)
        XCTAssertNil(controller.notice)
        let verified = try host.capture()
        XCTAssertEqual(try verified.sample("ready.status").value, "Permission verified. Ready to clean.")
        try verified.assertStable(["ready.summary", "ready.start", "ready.status", "ready.footer"], from: ready)
        for anchor in anchors + ["permission.timestamp"] { XCTAssertEqual(verified.count(anchor), 0) }
    }

    func testSessionHUDKeepsActionAnchoredAndCountdownCentered() throws {
        let harness = SessionHarness(targets: .pointerOnly)
        defer { harness.cleanup() }
        harness.store.saveShortcut(CleaningShortcut(key: CGKeyCode(kVK_Space), flags: CleaningShortcut.allowedModifierMask))
        let controller = harness.controller
        let host = LayoutHost(CleaningView(controller: controller), size: CleaningView.size)
        let anchors = ["session.orb", "session.guide", "session.actionSlot", "session.footer"]
        let ready = try host.capture()

        func checkGuide(_ name: String, in layout: LayoutSnapshot) throws {
            let slot = try layout.frame("session.guide")
            let guide = try layout.frame(name)
            XCTAssertTrue(slot.contains(guide), "\(name): \(guide) within \(slot)")
            XCTAssertEqual(slot.midY, guide.midY, accuracy: 0.5, name)
        }

        harness.keysReleased = false
        controller.startCleaning()
        XCTAssertEqual(controller.display, .preparing)
        let pointerPreparing = try host.capture()
        XCTAssertEqual(pointerPreparing.count("session.pointerWarning"), 1)
        XCTAssertEqual(pointerPreparing.count("session.touchBarWarning"), 0)
        XCTAssertEqual(pointerPreparing.count("session.footerText"), 0)
        try checkGuide("session.releaseGuide", in: pointerPreparing)
        XCTAssertEqual(pointerPreparing.count("session.countdown"), 0)
        XCTAssertEqual(try pointerPreparing.sample("session.action").value, "Cancel")
        harness.keysReleased = true
        controller.tick()
        let pointerLocked = try host.capture()
        try pointerLocked.assertStable(anchors + ["session.pointerWarning"], from: pointerPreparing)
        XCTAssertEqual(pointerLocked.count("session.action"), 0)
        try checkGuide("session.holdGuide", in: pointerLocked)
        XCTAssertLessThanOrEqual(try pointerLocked.frame("session.footerText").maxY, 462)
        harness.time += 60
        controller.tick()
        XCTAssertEqual(controller.display, .ready)

        controller.setLockKeyboard(true)
        controller.setLockPointer(false)
        harness.hasTouchBar = true
        harness.keysReleased = false
        controller.startCleaning()
        let keyboardPreparing = try host.capture()
        try keyboardPreparing.assertStable(anchors + ["session.action"], from: pointerPreparing)
        XCTAssertEqual(keyboardPreparing.count("session.pointerWarning"), 0)
        XCTAssertEqual(keyboardPreparing.count("session.touchBarWarning"), 0)
        harness.keysReleased = true
        controller.tick()
        let tenMinutes = try host.capture()
        try tenMinutes.assertStable(anchors + ["session.action"], from: keyboardPreparing)
        XCTAssertEqual(try tenMinutes.sample("session.action").value, "End Cleaning")
        XCTAssertEqual(try tenMinutes.sample("session.digits").value, "10:00")
        harness.time += 1
        let shortcut = controller.shortcut
        XCTAssertTrue(harness.blocker.send(.down(shortcut.key, flags: shortcut.flags, repeated: false)))
        controller.tick()
        let nineMinutes = try host.capture()
        XCTAssertEqual(try nineMinutes.sample("session.digits").value, "9:59")
        try nineMinutes.assertStable(anchors + ["session.action", "session.countdown", "session.footerText"], from: tenMinutes)
        XCTAssertEqual(try nineMinutes.frame("session.digits").midX, try tenMinutes.frame("session.digits").midX, accuracy: 0.5)
        XCTAssertEqual(try nineMinutes.frame("session.digits").midY, try tenMinutes.frame("session.digits").midY, accuracy: 0.5)
        harness.time += 0.5
        controller.tick()
        let holding = try host.capture()
        try checkGuide("session.holdingGuide", in: holding)
        XCTAssertEqual(holding.count("session.holdGuide"), 0)
        try holding.assertStable(anchors + ["session.action", "session.countdown", "session.footerText"], from: nineMinutes)

        harness.touchBarCanDismiss = false
        controller.endFromWindow()
        XCTAssertNotNil(controller.touchBarNotice)
        let draining = try host.capture()
        try draining.assertStable(["ready.summary", "ready.start", "ready.status", "ready.footer"], from: ready)
        XCTAssertEqual(try draining.sample("ready.status").value, controller.touchBarNotice)
        XCTAssertFalse(try draining.sample("ready.start").isEnabled)
        XCTAssertTrue(harness.blocker.send(.up(shortcut.key)))
        XCTAssertTrue(harness.blocker.send(.modifiers([])))
        controller.tick()
        XCTAssertTrue(controller.canStart)
        controller.setLockPointer(true)
        controller.setLockKeyboard(false)
        harness.keysReleased = false
        controller.startCleaning()
        XCTAssertEqual(controller.display, .preparing)
        let warningPreparing = try host.capture()
        try warningPreparing.assertStable(
            anchors + ["session.pointerWarning", "session.action", "session.releaseGuide"], from: pointerPreparing
        )
        XCTAssertEqual(try warningPreparing.sample("session.touchBarWarning").value, controller.touchBarNotice)
        harness.keysReleased = true
        controller.tick()
        let warningLocked = try host.capture()
        try warningLocked.assertStable(
            anchors + ["session.pointerWarning", "session.holdGuide", "session.footerText"], from: pointerLocked
        )
        try warningLocked.assertStable(["session.touchBarWarning"], from: warningPreparing)
        XCTAssertEqual(warningLocked.count("session.action"), 0)
        harness.touchBarCanDismiss = true
    }

    func testActivationDuringRecorderFocusCannotRestartTrackpadMonitoring() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setMiddleClick(true)
        controller.setTapDrag(true)
        controller.openSettings()
        controller.focusWindowForRecording = { [weak controller] in
            // Bringing the panel forward can synchronously deliver applicationDidBecomeActive.
            controller?.refreshTrackpad()
        }
        controller.beginShortcutRecording()
        XCTAssertTrue(controller.isRecordingShortcut)
        XCTAssertFalse(harness.trackpad.running)
        controller.cancelShortcutRecording()
        XCTAssertTrue(harness.trackpad.middleClick)
        XCTAssertEqual(harness.trackpad.drag, .standard)
    }

    func testSessionInterruptionDuringRecorderFocusCancelsAcquisition() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setTapDrag(true)
        controller.openSettings()
        controller.focusWindowForRecording = { [weak controller] in
            controller?.endForSessionChange(.screenLock)
        }
        controller.beginShortcutRecording()
        XCTAssertFalse(controller.isRecordingShortcut)
        XCTAssertFalse(harness.hotKey.isRecording)
        XCTAssertFalse(harness.trackpad.running)
        controller.resumeAfterSessionChange(.screenLock)
        XCTAssertTrue(harness.trackpad.running)
    }

    func testGestureTapWaitsForRecorderToDrainEscapeRelease() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        harness.blocker.recordingSucceeds = true
        controller.setTapDrag(true)
        controller.openSettings()
        controller.beginShortcutRecording()
        XCTAssertTrue(controller.usesEventTapForRecording)
        let escape = CGKeyCode(kVK_Escape)
        XCTAssertTrue(harness.blocker.send(.down(escape, flags: [], repeated: false)))
        XCTAssertFalse(controller.isRecordingShortcut)
        controller.refreshTrackpad()
        XCTAssertFalse(harness.trackpad.running)
        XCTAssertTrue(harness.blocker.send(.up(escape)))
        XCTAssertFalse(harness.blocker.isActive)
        XCTAssertFalse(controller.usesEventTapForRecording)
        XCTAssertEqual(harness.trackpad.drag, .standard)
    }

    func testDeniedCleaningStartTearsDownExistingGestureTap() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setTapDrag(true)
        controller.setMiddleClick(true)
        XCTAssertTrue(harness.trackpad.running)
        harness.hasAccess = false
        controller.startCleaning()
        XCTAssertEqual(controller.notice, .accessRequired)
        XCTAssertTrue(controller.middleClickUnavailable)
        XCTAssertEqual(controller.tapDragIssue, .access)
        XCTAssertFalse(harness.trackpad.running)
        XCTAssertTrue(harness.blocker.startedTargets.isEmpty)
        harness.hasAccess = true
        controller.refreshTrackpad()
        XCTAssertTrue(harness.trackpad.middleClick)
        XCTAssertNotNil(harness.trackpad.drag)
    }

    func testLateWakeAfterStopCannotReinstallGestures() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setTapDrag(true)
        controller.endForSessionChange(.sleep)
        controller.stop()
        controller.resumeAfterSessionChange(.sleep)
        XCTAssertFalse(harness.trackpad.running)
    }

    func testDragIsIndependentAndWindowPersistsWithinBounds() {
        let harness = SessionHarness(targets: .pointerOnly)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.beginStandby()
        XCTAssertFalse(controller.tapDragEnabled)
        XCTAssertEqual(controller.tapDragWindow.milliseconds, 150)
        controller.setTapDrag(true)
        XCTAssertEqual(harness.trackpad.drag, .standard)
        XCTAssertFalse(harness.trackpad.middleClick)
        controller.setTapDragWindow(80)
        XCTAssertEqual(harness.store.load().tapDragWindow.milliseconds, 100)
        controller.setTapDragWindow(400)
        XCTAssertEqual(harness.trackpad.drag?.milliseconds, 300)
        controller.setMiddleClick(true)
        XCTAssertTrue(harness.trackpad.middleClick)
        XCTAssertTrue(harness.store.load().tapDragEnabled)
        controller.setTapDrag(false)
        XCTAssertNil(harness.trackpad.drag)
        XCTAssertTrue(harness.trackpad.middleClick)
        XCTAssertFalse(harness.store.load().tapDragEnabled)
        XCTAssertEqual(harness.store.load().targets, .pointerOnly)
    }

    func testDragConflictOrUnavailableFilterLeavesPassiveMiddleClickWorking() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.store.saveTapDrag(enabled: true, window: .standard)
        harness.store.saveMiddleClick(true)
        let controller = harness.controller
        for issue in [InputAccess.TapDragIssue.systemDragging, .tapToClickOff, .access] {
            harness.tapDragIssue = issue == .access ? nil : issue
            harness.trackpad.filteringAvailable = issue != .access
            controller.refreshTrackpad()
            XCTAssertEqual(controller.tapDragIssue, issue)
            XCTAssertFalse(controller.middleClickUnavailable)
            XCTAssertTrue(harness.trackpad.middleClick)
            XCTAssertNil(harness.trackpad.drag)
        }
        harness.trackpad.filteringAvailable = true
        controller.refreshTrackpad()
        XCTAssertNil(controller.tapDragIssue)
        XCTAssertEqual(harness.trackpad.drag, .standard)
        XCTAssertTrue(harness.trackpad.middleClick)
    }

    func testDragSuspendsBeforeEachLockAndResumesAfterReleaseOrInterruption() {
        for targets in [LockTargets.keyboardOnly, .pointerOnly, .both] {
            let harness = SessionHarness(targets: targets)
            defer { harness.cleanup() }
            let controller = harness.controller
            controller.setTapDrag(true)
            controller.openSettings()
            controller.beginShortcutRecording()
            XCTAssertFalse(harness.trackpad.running)
            controller.cancelShortcutRecording()
            XCTAssertEqual(harness.trackpad.drag, .standard)
            harness.keysReleased = false
            controller.startCleaning()
            XCTAssertFalse(harness.trackpad.running)
            harness.keysReleased = true
            controller.tick()
            assertLocked(controller, targets: targets)
            XCTAssertFalse(harness.trackpad.running)
            harness.time += targets.duration
            controller.tick()
            XCTAssertEqual(harness.trackpad.drag, .standard)
            controller.startCleaning()
            controller.endForSessionChange(.sleep)
            XCTAssertFalse(harness.trackpad.running)
            controller.resumeAfterSessionChange(.sleep)
            XCTAssertEqual(harness.trackpad.drag, .standard)
            controller.stop()
            XCTAssertFalse(harness.trackpad.running)
        }
    }

    func testMiddleClickIsOptInAndPersistsWithoutChangingCleaningTargets() {
        let harness = SessionHarness(targets: .pointerOnly)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.beginStandby()
        XCTAssertFalse(controller.threeFingerMiddleClick)
        XCTAssertFalse(harness.trackpad.running)
        controller.setMiddleClick(true)
        XCTAssertTrue(harness.trackpad.running)
        XCTAssertTrue(harness.store.load().threeFingerMiddleClick)
        XCTAssertEqual(harness.store.load().targets, .pointerOnly)
        controller.setMiddleClick(false)
        XCTAssertFalse(harness.trackpad.running)
        XCTAssertFalse(harness.store.load().threeFingerMiddleClick)
    }

    func testMiddleClickPausesBeforeLockAndResumesOnTimeoutInEveryMode() {
        for targets in [LockTargets.keyboardOnly, .pointerOnly, .both] {
            let harness = SessionHarness(targets: targets)
            defer { harness.cleanup() }
            harness.store.saveMiddleClick(true)
            let controller = harness.controller
            controller.beginStandby()
            XCTAssertTrue(harness.trackpad.running)
            harness.keysReleased = false
            controller.startCleaning()
            XCTAssertEqual(controller.display, .preparing)
            XCTAssertFalse(harness.trackpad.running)
            harness.keysReleased = true
            controller.tick()
            assertLocked(controller, targets: targets)
            XCTAssertFalse(harness.trackpad.running)
            harness.time += targets.duration
            controller.tick()
            assertInputRestored(harness)
            XCTAssertTrue(harness.trackpad.running)
        }
    }

    func testMiddleClickWaitsForUnlockKeyReleaseAndStopsOnQuit() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setMiddleClick(true)
        controller.startCleaning()
        let shortcut = controller.shortcut
        XCTAssertTrue(harness.blocker.send(.down(shortcut.key, flags: shortcut.flags, repeated: false)))
        harness.time += CleaningSession.holdDuration
        controller.tick()
        XCTAssertFalse(harness.trackpad.running)
        XCTAssertFalse(controller.canStart)
        XCTAssertTrue(harness.blocker.send(.up(shortcut.key)))
        XCTAssertTrue(harness.blocker.send(.modifiers([])))
        controller.tick()
        XCTAssertTrue(harness.trackpad.running)
        controller.stop()
        XCTAssertFalse(harness.trackpad.running)
    }

    func testRecordingAndOverlappingSessionChangesPauseMiddleClick() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setMiddleClick(true)
        controller.openSettings()
        controller.beginShortcutRecording()
        XCTAssertFalse(harness.trackpad.running)
        controller.cancelShortcutRecording()
        XCTAssertTrue(harness.trackpad.running)
        controller.startCleaning()
        controller.endForSessionChange(.screenLock)
        controller.endForSessionChange(.sleep)
        controller.resumeAfterSessionChange(.sleep)
        XCTAssertFalse(harness.trackpad.running)
        controller.resumeAfterSessionChange(.screenLock)
        XCTAssertTrue(harness.trackpad.running)
    }

    func testUnavailableGestureMonitorDoesNotBreakCleaningAndCanRecover() {
        let harness = SessionHarness(targets: .keyboardOnly)
        defer { harness.cleanup() }
        let controller = harness.controller
        harness.trackpad.available = false
        controller.setMiddleClick(true)
        XCTAssertTrue(controller.middleClickUnavailable)
        controller.startCleaning()
        assertLocked(controller, targets: .keyboardOnly)
        harness.trackpad.available = true
        controller.endFromWindow()
        XCTAssertTrue(harness.trackpad.running)
        XCTAssertFalse(controller.middleClickUnavailable)
        harness.hasAccess = false
        controller.openSettings()
        XCTAssertFalse(harness.trackpad.running)
        XCTAssertTrue(controller.middleClickUnavailable)
    }

    func testGlobalShortcutIncludesKeyboardWithSavedPointerOnlySelection() {
        let harness = SessionHarness(targets: .pointerOnly)
        defer { harness.cleanup() }
        let controller = harness.controller

        harness.hotKey.onPress?()

        assertLocked(controller, targets: .both)
        XCTAssertEqual(controller.targets, .pointerOnly)
        XCTAssertEqual(harness.store.load().targets, .pointerOnly, "A shortcut must not rewrite the button's selection.")
        XCTAssertEqual(harness.blocker.startedTargets, [.both])
        XCTAssertEqual(harness.pointerAssociations, [false])
        XCTAssertTrue(harness.blocker.send(.modifiers(.maskCommand)))
        XCTAssertTrue(harness.blocker.send(.down(CGKeyCode(kVK_Space), flags: .maskCommand, repeated: false)))
        XCTAssertTrue(harness.blocker.send(.up(CGKeyCode(kVK_Space))))
        XCTAssertTrue(harness.blocker.send(.modifiers(.maskSecondaryFn)))
        XCTAssertTrue(harness.blocker.send(.media))
    }

    func testExplicitPointerOnlyStartStillAllowsKeyboardAndMediaKeys() {
        let harness = SessionHarness(targets: .pointerOnly)
        defer { harness.cleanup() }

        harness.controller.startCleaning()

        assertLocked(harness.controller, targets: .pointerOnly)
        XCTAssertTrue(harness.blocker.suppressPointer)
        XCTAssertFalse(harness.blocker.send(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false)))
        XCTAssertFalse(harness.blocker.send(.modifiers(.maskCommand)))
        XCTAssertFalse(harness.blocker.send(.media))
        XCTAssertTrue(harness.pointerAssociations.isEmpty)
        XCTAssertEqual(harness.touchBarPresentations, 0)
    }

    func testKeyboardOnlyShortcutLeavesPointerAvailableAndWindowCanUnlock() {
        let harness = SessionHarness(targets: .keyboardOnly)
        defer { harness.cleanup() }
        let controller = harness.controller

        harness.hotKey.onPress?()

        assertLocked(controller, targets: .keyboardOnly)
        XCTAssertFalse(harness.blocker.suppressPointer)
        XCTAssertTrue(harness.pointerAssociations.isEmpty)
        controller.endFromWindow()
        assertInputRestored(harness)
    }

    func testPreparationUsesShortcutTargetsAndWaitsForReleasedKeysAndVisibleHUD() {
        let harness = SessionHarness(targets: .pointerOnly)
        defer { harness.cleanup() }
        harness.keysReleased = false
        let controller = harness.controller

        harness.hotKey.onPress?()
        XCTAssertEqual(controller.display, .preparing)
        XCTAssertEqual(controller.activeTargets, .both)
        XCTAssertTrue(harness.blocker.startedTargets.isEmpty)

        harness.keysReleased = true
        harness.hudVisible = false
        controller.tick()
        XCTAssertEqual(controller.display, .preparing)
        XCTAssertTrue(harness.blocker.startedTargets.isEmpty)

        harness.hudVisible = true
        controller.tick()
        assertLocked(controller, targets: .both)
    }

    func testPreparationExpiresWithoutClaimingInputIsLocked() {
        for hudVisible in [true, false] {
            let harness = SessionHarness(targets: .both)
            defer { harness.cleanup() }
            harness.keysReleased = false
            harness.hudVisible = hudVisible
            harness.controller.startCleaning()
            harness.time += 3
            harness.controller.tick()

            XCTAssertEqual(harness.controller.notice, hudVisible ? .releaseKeys : .hudUnavailable)
            XCTAssertTrue(harness.blocker.startedTargets.isEmpty)
            assertInputRestored(harness)
        }
    }

    func testFailedTapNeverStartsCleaningOrAcquiresPointerAndTouchBar() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.blocker.startSucceeds = false
        harness.controller.startCleaning()

        XCTAssertEqual(harness.controller.notice, .tapUnavailable)
        XCTAssertTrue(harness.pointerAssociations.isEmpty)
        XCTAssertEqual(harness.touchBarPresentations, 0)
        assertInputRestored(harness)
    }

    func testTapInstallationDeadlineIsCheckedAfterAcquisition() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.blocker.onStart = { harness.time += 3 }
        harness.controller.startCleaning()

        XCTAssertEqual(harness.controller.notice, .releaseKeys)
        assertInputRestored(harness)
    }

    func testTouchBarFailureRefusesPartialLockAndRestoresPointer() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.hasTouchBar = true
        harness.touchBarCanPresent = false
        harness.controller.startCleaning()

        XCTAssertEqual(harness.controller.notice, .touchBarUnavailable)
        XCTAssertEqual(harness.pointerAssociations, [false, true])
        assertInputRestored(harness)
    }

    func testKeyboardEventsAreSuppressedWhileTouchBarPresentationCompletes() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.hasTouchBar = true
        harness.onTouchBarPresent = {
            XCTAssertEqual(harness.controller.display, .preparing)
            XCTAssertTrue(harness.blocker.send(.modifiers(.maskAlternate)))
            XCTAssertTrue(harness.blocker.send(.media))
        }
        harness.controller.startCleaning()
        assertLocked(harness.controller, targets: .both)
    }

    func testDisabledTapDuringTouchBarPresentationCannotCommitLockedState() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.hasTouchBar = true
        harness.onTouchBarPresent = { harness.blocker.disable() }
        harness.controller.startCleaning()

        XCTAssertEqual(harness.controller.notice, .interrupted)
        XCTAssertGreaterThan(harness.touchBarDismissals, 0)
        assertInputRestored(harness)
    }

    func testShortcutPressedDuringTouchBarPresentationPreventsLockCommit() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.hasTouchBar = true
        harness.onTouchBarPresent = { harness.keysReleased = false }
        harness.controller.startCleaning()

        XCTAssertEqual(harness.controller.notice, .releaseKeys)
        assertInputRestored(harness)
    }

    func testHUDDisappearingDuringAcquisitionOrWhileLockedEndsCleaning() {
        for duringAcquisition in [true, false] {
            let harness = SessionHarness(targets: .both)
            defer { harness.cleanup() }
            harness.hasTouchBar = true
            if duringAcquisition {
                harness.onTouchBarPresent = { harness.hudVisible = false }
            }
            harness.controller.startCleaning()
            if !duringAcquisition {
                assertLocked(harness.controller, targets: .both)
                harness.hudVisible = false
                harness.controller.tick()
            }

            XCTAssertEqual(harness.controller.notice, .interrupted)
            assertInputRestored(harness)
        }
    }

    func testTapDisabledNotificationImmediatelyRestoresInputAndShowsInterruption() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.hasTouchBar = true
        harness.controller.startCleaning()
        assertLocked(harness.controller, targets: .both)

        harness.blocker.disable()

        XCTAssertEqual(harness.controller.notice, .interrupted)
        XCTAssertEqual(harness.pointerAssociations, [false, true])
        XCTAssertEqual(harness.touchBarDismissals, 1)
        assertInputRestored(harness)
    }

    func testLostTapIsDetectedEvenWithoutDisabledNotification() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        harness.controller.startCleaning()
        harness.blocker.isActive = false
        harness.controller.tick()

        XCTAssertEqual(harness.controller.notice, .interrupted)
        assertInputRestored(harness)
    }

    func testPermissionRevocationAndSecureInputEndAnActiveLock() {
        for secureInput in [true, false] {
            let harness = SessionHarness(targets: .both)
            defer { harness.cleanup() }
            harness.controller.startCleaning()
            harness.time += 0.6
            harness.secureInput = secureInput
            harness.hasAccess = secureInput
            harness.controller.tick()

            XCTAssertEqual(harness.controller.notice, secureInput ? .secureInput : .accessRequired)
            assertInputRestored(harness)
        }
    }

    func testFocusLossAndSessionInterruptionRestoreInput() {
        for focusLost in [true, false] {
            let harness = SessionHarness(targets: .both)
            defer { harness.cleanup() }
            harness.hasTouchBar = true
            harness.controller.startCleaning()
            if focusLost {
                harness.appActive = false
                harness.controller.endOnDeactivation()
                XCTAssertEqual(harness.controller.notice, .focusLost)
            } else {
                harness.controller.endForSessionChange()
            }

            XCTAssertEqual(harness.pointerAssociations, [false, true])
            XCTAssertEqual(harness.touchBarDismissals, 1)
            assertInputRestored(harness)
        }
    }

    func testTimeoutRestoresInputInEveryLockMode() {
        for targets in [LockTargets.both, .keyboardOnly, .pointerOnly] {
            let harness = SessionHarness(targets: targets)
            defer { harness.cleanup() }
            harness.controller.startCleaning()
            assertLocked(harness.controller, targets: targets)
            harness.time += targets.duration
            harness.controller.tick()
            assertInputRestored(harness)
        }
    }

    func testHoldUnlockDrainsShortcutTailThenRestoresNormalTyping() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.startCleaning()
        let shortcut = controller.shortcut
        XCTAssertTrue(harness.blocker.send(.modifiers(shortcut.flags)))
        XCTAssertTrue(harness.blocker.send(.down(shortcut.key, flags: shortcut.flags, repeated: false)))

        harness.time += CleaningSession.holdDuration
        controller.tick()
        XCTAssertEqual(controller.display, .ready)
        XCTAssertTrue(harness.blocker.isActive, "Drain repeats and releases before removing the tap.")
        XCTAssertFalse(harness.blocker.suppressPointer)
        XCTAssertTrue(harness.blocker.send(.down(shortcut.key, flags: shortcut.flags, repeated: true)))
        XCTAssertFalse(harness.blocker.send(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false)))
        XCTAssertTrue(harness.blocker.send(.up(shortcut.key)))
        XCTAssertTrue(harness.blocker.send(.modifiers([])))
        controller.tick()
        assertInputRestored(harness)
    }

    func testGlobalShortcutPromotedToBothWaitsForSideButtonOrExpires() {
        for releaseBeforeDeadline in [true, false] {
            let harness = SessionHarness(targets: .pointerOnly)
            defer { harness.cleanup() }
            let controller = harness.controller
            harness.pressedMouseButtonsMask = 1 << 3

            harness.hotKey.onPress?()
            XCTAssertEqual(controller.display, .preparing)
            XCTAssertEqual(controller.activeTargets, .both)
            XCTAssertTrue(harness.blocker.startedTargets.isEmpty)
            XCTAssertTrue(harness.pointerAssociations.isEmpty)
            XCTAssertGreaterThan(harness.pointerButtonProbeCount, 0)

            if releaseBeforeDeadline {
                // Primary bits in NSEvent.pressedMouseButtons alone must not block once HID primaries and extra bits are clear.
                harness.pressedMouseButtonsMask = (1 << 0) | (1 << 1) | (1 << 2)
                controller.tick()
                assertLocked(controller, targets: .both)
                XCTAssertEqual(controller.targets, .pointerOnly)
                XCTAssertEqual(harness.blocker.startedTargets, [.both])
                XCTAssertTrue(harness.blocker.suppressPointer)
                XCTAssertEqual(harness.pointerAssociations, [false])
                XCTAssertTrue(harness.blocker.send(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false)))
            } else {
                harness.time += 3
                controller.tick()
                XCTAssertEqual(controller.notice, .releaseKeys)
                XCTAssertTrue(harness.blocker.startedTargets.isEmpty)
                XCTAssertTrue(harness.pointerAssociations.isEmpty)
                assertInputRestored(harness)
            }
        }
    }

    func testSideButtonPressedDuringAcquisitionPreventsLockCommitAndRestoresAllInput() {
        for pressDuringTouchBar in [false, true] {
            let harness = SessionHarness(targets: .both)
            defer { harness.cleanup() }
            harness.hasTouchBar = true
            if pressDuringTouchBar {
                harness.onTouchBarPresent = { harness.pressedMouseButtonsMask = 1 << 4 }
            } else {
                harness.blocker.onStart = { harness.pressedMouseButtonsMask = 1 << 3 }
            }

            harness.controller.startCleaning()

            XCTAssertEqual(harness.controller.notice, .releaseKeys)
            XCTAssertNil(harness.controller.touchBarNotice)
            XCTAssertEqual(harness.blocker.startedTargets, [.both])
            XCTAssertEqual(harness.touchBarPresentations, 1)
            XCTAssertEqual(harness.touchBarDismissals, 1)
            XCTAssertEqual(harness.pointerAssociations, [false, true])
            XCTAssertTrue(harness.hotKey.isRegistered)
            assertInputRestored(harness)
        }
    }

    func testKeyboardOnlySkipsPointerButtonProbesAndLocksNormally() {
        for viaShortcut in [false, true] {
            let harness = SessionHarness(targets: .keyboardOnly)
            defer { harness.cleanup() }
            let controller = harness.controller
            harness.pressedPrimaryButtons = [.left, .right, .center]
            harness.pressedMouseButtonsMask = (1 << 0) | (1 << 3) | (1 << 4)

            if viaShortcut {
                harness.hotKey.onPress?()
            } else {
                controller.startCleaning()
            }

            assertLocked(controller, targets: .keyboardOnly)
            XCTAssertEqual(harness.pointerButtonProbeCount, 0)
            XCTAssertEqual(harness.blocker.startedTargets, [.keyboardOnly])
            XCTAssertFalse(harness.blocker.suppressPointer)
            XCTAssertTrue(harness.pointerAssociations.isEmpty)
            XCTAssertTrue(harness.blocker.send(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false)))
            XCTAssertTrue(harness.blocker.send(.up(CGKeyCode(kVK_ANSI_A))))

            controller.endFromWindow()
            XCTAssertEqual(harness.pointerButtonProbeCount, 0)
            assertInputRestored(harness)
        }
    }

    func testExplicitPointerOnlyWaitsForPointerButtonsAndAllowsNextSession() {
        let harness = SessionHarness(targets: .pointerOnly)
        defer { harness.cleanup() }
        let controller = harness.controller

        harness.pressedMouseButtonsMask = 1 << 3
        controller.startCleaning()
        XCTAssertEqual(controller.display, .preparing)
        XCTAssertEqual(controller.activeTargets, .pointerOnly)
        XCTAssertTrue(harness.blocker.startedTargets.isEmpty)
        XCTAssertGreaterThan(harness.pointerButtonProbeCount, 0)

        harness.time += 3
        controller.tick()
        XCTAssertEqual(controller.notice, .releaseKeys)
        XCTAssertTrue(harness.blocker.startedTargets.isEmpty)
        assertInputRestored(harness)

        harness.pressedPrimaryButtons = [.left]
        harness.pressedMouseButtonsMask = 1 << 4
        controller.startCleaning()
        XCTAssertEqual(controller.display, .preparing)
        XCTAssertNil(controller.notice)
        XCTAssertTrue(harness.blocker.startedTargets.isEmpty)

        harness.pressedPrimaryButtons = []
        controller.tick()
        XCTAssertEqual(controller.display, .preparing)
        XCTAssertTrue(harness.blocker.startedTargets.isEmpty)

        harness.pressedMouseButtonsMask = 0
        controller.tick()
        assertLocked(controller, targets: .pointerOnly)
        XCTAssertEqual(harness.blocker.startedTargets, [.pointerOnly])
        XCTAssertTrue(harness.blocker.suppressPointer)
        XCTAssertFalse(harness.blocker.send(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false)))
        XCTAssertTrue(harness.pointerAssociations.isEmpty)
        XCTAssertEqual(harness.touchBarPresentations, 0)

        controller.endFromWindow()
        assertInputRestored(harness)

        controller.startCleaning()
        assertLocked(controller, targets: .pointerOnly)
        XCTAssertEqual(harness.blocker.startedTargets, [.pointerOnly, .pointerOnly])
        XCTAssertTrue(harness.blocker.suppressPointer)
    }

    private func assertLocked(_ controller: SessionController, targets: LockTargets,
                              file: StaticString = #filePath, line: UInt = #line) {
        guard case .locked(let actualTargets, _, _, _, _) = controller.display else {
            return XCTFail("Expected verified cleaning lock, got \(controller.display), notice \(String(describing: controller.notice))",
                           file: file, line: line)
        }
        XCTAssertEqual(actualTargets, targets, file: file, line: line)
        XCTAssertEqual(controller.activeTargets, targets, file: file, line: line)
        XCTAssertNil(controller.notice, file: file, line: line)
    }

    private func assertInputRestored(_ harness: SessionHarness,
                                     file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertEqual(harness.controller.display, .ready, file: file, line: line)
        XCTAssertTrue(harness.controller.canStart, file: file, line: line)
        XCTAssertFalse(harness.blocker.isActive, file: file, line: line)
        XCTAssertFalse(harness.blocker.suppressPointer, file: file, line: line)
        XCTAssertFalse(harness.blocker.send(.down(CGKeyCode(kVK_ANSI_A), flags: [], repeated: false)),
                       file: file, line: line)
    }
}

@MainActor
private final class SessionHarness {
    let blocker = TestInputBlocker()
    let trackpad = TestTrackpadMonitor()
    let hotKey = TestHotKey()
    let defaults: UserDefaults
    let suiteName = "KeyboardCleanTests.\(UUID().uuidString)"
    let store: SettingsStore
    var time: TimeInterval = 100
    var hasAccess = true
    var tapDragIssue: InputAccess.TapDragIssue?
    var secureInput = false
    var tapInstallable = true
    var loginStatus: SMAppService.Status = .notRegistered
    var loginWriteFails = false
    var keysReleased = true
    var pressedPrimaryButtons: Set<CGMouseButton> = []
    var pressedMouseButtonsMask: UInt = 0
    var pointerButtonProbeCount = 0
    var hudVisible = true
    var appActive = true
    var hasTouchBar = false
    var touchBarCanPresent = true
    var touchBarCanDismiss = true
    var onTouchBarPresent: (() -> Void)?
    var pointerAssociations: [Bool] = []
    var touchBarPresentations = 0
    var touchBarDismissals = 0

    lazy var controller: SessionController = {
        let environment = SessionController.Environment(
            uptime: { [unowned self] in self.time },
            canControlInput: { [unowned self] in self.hasAccess },
            tapDragIssue: { [unowned self] in self.tapDragIssue },
            secureInputIsOn: { [unowned self] in self.secureInput },
            shortcutIsReleased: { _ in true },
            canStartLock: { [unowned self] _ in self.keysReleased },
            pointerButtonsAreReleased: { [unowned self] in
                self.pointerButtonProbeCount += 1
                let pressedPrimary = self.pressedPrimaryButtons
                let pressedMask = self.pressedMouseButtonsMask
                return InputBlocker.pointerButtonsAreReleased(
                    for: .pointerOnly,
                    isPrimaryButtonPressed: { pressedPrimary.contains($0) },
                    pressedMouseButtonsMask: { pressedMask }
                )
            },
            appIsActive: { [unowned self] in self.appActive },
            associatePointer: { [unowned self] associated in
                self.pointerAssociations.append(associated)
                return true
            },
            activateApp: {},
            readLoginStatus: { [unowned self] in self.loginStatus },
            writeLoginRegistration: { [unowned self] _ in
                if self.loginWriteFails { throw CocoaError(.fileWriteNoPermission) }
            },
            canInstallTap: { [unowned self] _ in self.tapInstallable }
        )
        let touchBarLock = TouchBarLock(
            hasDisplay: { [unowned self] in self.hasTouchBar },
            present: { [unowned self] _ in
                self.touchBarPresentations += 1
                self.onTouchBarPresent?()
                return self.touchBarCanPresent
            },
            dismiss: { [unowned self] _ in
                self.touchBarDismissals += 1
                return self.touchBarCanDismiss
            }
        )
        let controller = SessionController(settingsStore: store, touchBarLock: touchBarLock,
                                           blocker: blocker, trackpad: trackpad, hotKey: hotKey, environment: environment)
        controller.isHudVisibleForLock = { [unowned self] in self.hudVisible }
        controller.showWindowForSession = { _ in }
        return controller
    }()

    init(targets: LockTargets) {
        defaults = UserDefaults(suiteName: suiteName)!
        store = SettingsStore(defaults: defaults)
        store.saveTargets(targets)
    }

    func cleanup() {
        controller.stop()
        blocker.onStart = nil
        onTouchBarPresent = nil
        defaults.removePersistentDomain(forName: suiteName)
    }
}

private final class TestTrackpadMonitor: TrackpadMonitoring {
    var available = true
    var filteringAvailable = true
    private(set) var running = false
    private(set) var drag: TapDragWindow?
    private(set) var middleClick = false

    func start(middleClick: Bool, drag: TapDragWindow?) -> Bool {
        self.middleClick = middleClick
        self.drag = drag
        running = available && (drag == nil || filteringAvailable)
        return running
    }

    func stop() {
        running = false
        drag = nil
        middleClick = false
    }
}

private final class TestInputBlocker: InputBlocking {
    var shouldSuppress: ((KeyboardInput) -> Bool)?
    var onDisabled: (() -> Void)?
    var isActive = false
    var suppressPointer = false
    var startSucceeds = true
    var recordingSucceeds = false
    var startedTargets: [LockTargets] = []
    var onStart: (() -> Void)?

    func start(targets: LockTargets, beforeAttempt: () -> Bool) -> Bool {
        startedTargets.append(targets)
        guard beforeAttempt() else { return false }
        onStart?()
        isActive = startSucceeds && beforeAttempt()
        return isActive
    }

    func startRecording() -> Bool {
        isActive = recordingSucceeds
        return isActive
    }

    func stop() {
        isActive = false
        suppressPointer = false
    }

    func disable() {
        isActive = false
        onDisabled?()
    }

    func send(_ input: KeyboardInput) -> Bool {
        isActive && shouldSuppress?(input) == true
    }
}

private final class TestHotKey: HotKeyRegistering {
    var onPress: (() -> Void)?
    var onRecordedExistingPress: (() -> Void)?
    var isRecording = false
    var isRegistered = false
    func register(_ shortcut: CleaningShortcut) -> Bool {
        isRegistered = true
        return true
    }
    func unregister() {
        isRegistered = false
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
        var frames: LayoutProbe.Value = [:]
    }

    private struct Root<Content: View>: View {
        var content: Content
        var size: CGSize
        @ObservedObject var state: State

        var body: some View {
            content
                .frame(width: size.width, height: size.height)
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
}
