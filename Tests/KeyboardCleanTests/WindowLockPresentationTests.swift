import AppKit
import XCTest
@testable import KeyboardClean

@MainActor
final class WindowLockPresentationTests: XCTestCase {
    func testCombinedLockKeepsForegroundWindowDuringPreparationAndLock() {
        let preparing = WindowPresentation.forDisplay(.preparing, preparingTargets: .both)
        let locked = WindowPresentation.forDisplay(.locked(
            targets: .both, shortcut: .defaultLock, seconds: 60, deadline: 160, holdProgress: 0
        ))

        for policy in [preparing, locked] {
            XCTAssertTrue(policy.isFloating)
            XCTAssertEqual(policy.level, .floating)
            XCTAssertEqual(policy.collectionBehavior, [.canJoinAllSpaces, .fullScreenAuxiliary])
            XCTAssertFalse(policy.isNonActivating, "Full locks must retain foreground access to freeze the cursor.")
            XCTAssertTrue(policy.canBecomeMain)
            XCTAssertTrue(policy.activatesOnShow)
        }
    }

    func testSingleTargetModesDoNotStealForegroundFromOtherApps() {
        for targets in [LockTargets.keyboardOnly, .pointerOnly] {
            let preparing = WindowPresentation.forDisplay(.preparing, preparingTargets: targets)
            let locked = WindowPresentation.forDisplay(.locked(
                targets: targets, shortcut: .defaultLock, seconds: 60, deadline: 160, holdProgress: 0
            ))
            for policy in [preparing, locked] {
                XCTAssertTrue(policy.isNonActivating)
                XCTAssertFalse(policy.canBecomeMain)
                XCTAssertFalse(policy.activatesOnShow)
            }
        }
    }

    func testCombinedLockRestoresActivatingPanelStyleAfterKeyboardOnlyHUD() {
        let panel = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 520, height: 480),
                            styleMask: [.borderless], backing: .buffered, defer: false)
        WindowPresentation.cleaningHUD.apply(to: panel)
        XCTAssertTrue(panel.styleMask.contains(.nonactivatingPanel))

        WindowPresentation.forDisplay(.preparing, preparingTargets: .both).apply(to: panel)
        XCTAssertFalse(panel.styleMask.contains(.nonactivatingPanel))
        XCTAssertEqual(panel.level, .floating)
    }
}
