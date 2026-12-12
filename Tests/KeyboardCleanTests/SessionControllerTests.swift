import AppKit
import Carbon.HIToolbox
import CoreGraphics
import SwiftUI
import XCTest
@testable import KeyboardClean

@MainActor
final class SessionControllerTests: XCTestCase {
    func testTrackpadSettingsFitPanelWithNativeDragAndPermissionWarnings() {
        let harness = SessionHarness(targets: .both)
        defer { harness.cleanup() }
        let controller = harness.controller
        controller.setMiddleClick(true)
        controller.setTapDrag(true)
        let size = CleaningView.size
        let availableHeight = size.height - 18 - 32 - 16 - 18
        for issue in [nil, InputAccess.TapDragIssue.systemDragging, .tapToClickOff, .access] {
            harness.tapDragIssue = issue
            harness.hasAccess = issue != .access
            controller.refreshTrackpad()
            let content = TrackpadSettingsView(controller: controller)
                .frame(width: size.width - 44)
                .fixedSize(horizontal: false, vertical: true)
            let height = NSHostingView(rootView: content).fittingSize.height
            XCTAssertGreaterThan(height, 0)
            XCTAssertLessThanOrEqual(height, availableHeight, "Trackpad settings overflow for \(String(describing: issue))")
        }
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
    var keysReleased = true
    var pressedPrimaryButtons: Set<CGMouseButton> = []
    var pressedMouseButtonsMask: UInt = 0
    var pointerButtonProbeCount = 0
    var hudVisible = true
    var appActive = true
    var hasTouchBar = false
    var touchBarCanPresent = true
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
            activateApp: {}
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
                return true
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
