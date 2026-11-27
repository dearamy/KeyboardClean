import AppKit
import XCTest
@testable import KeyboardClean

final class TouchBarLockTests: XCTestCase {
    func testNoTouchBarSkipsPresentation() async {
        await MainActor.run {
            let lock = TouchBarLock(hasDisplay: { false }, present: { _ in
                XCTFail("No bar should be presented without a display.")
                return false
            }, dismiss: { _ in
                XCTFail("No bar was presented.")
                return false
            })

            XCTAssertEqual(lock.start(), .noDisplay)
            XCTAssertTrue(lock.stop())
        }
    }

    func testLockBarUsesPassiveItemsAndDismissesTheSameBar() async {
        await MainActor.run {
            _ = NSApplication.shared
            var shown: NSTouchBar?
            var dismissed: [NSTouchBar] = []
            let lock = TouchBarLock(hasDisplay: { true }, present: {
                shown = $0
                return true
            }, dismiss: {
                dismissed.append($0)
                return true
            })

            XCTAssertEqual(lock.start(), .presented)
            guard let bar = shown,
                  let labelID = bar.defaultItemIdentifiers.first,
                  let escapeID = bar.escapeKeyReplacementItemIdentifier,
                  let labelItem = bar.templateItems.first(where: { $0.identifier == labelID }) as? NSCustomTouchBarItem,
                  let label = labelItem.view as? NSTextField,
                  let escapeItem = bar.templateItems.first(where: { $0.identifier == escapeID }) as? NSCustomTouchBarItem
            else {
                return XCTFail("Expected a lock label and a passive Escape replacement.")
            }
            XCTAssertEqual(bar.defaultItemIdentifiers.count, 1)
            XCTAssertFalse(label.isEditable)
            XCTAssertFalse(label.isSelectable)
            XCTAssertFalse(escapeItem.view is NSControl)
            XCTAssertTrue(lock.stop())
            XCTAssertTrue(lock.stop())
            XCTAssertEqual(dismissed.count, 1)
            XCTAssertTrue(dismissed.first === bar)
        }
    }

    func testDismissFailureCanBeRetriedBeforeAnotherSession() async {
        await MainActor.run {
            _ = NSApplication.shared
            var presentations = 0
            var dismissals = 0
            let lock = TouchBarLock(hasDisplay: { true }, present: { _ in
                presentations += 1
                return true
            }, dismiss: { _ in
                dismissals += 1
                return dismissals == 3
            })

            XCTAssertEqual(lock.start(), .presented)
            XCTAssertFalse(lock.stop())
            XCTAssertEqual(lock.start(), .unavailable)
            XCTAssertEqual(presentations, 1)
            XCTAssertTrue(lock.stop())
            XCTAssertEqual(dismissals, 3)
        }
    }

    func testFailedPresentationLeavesNothingToDismiss() async {
        await MainActor.run {
            _ = NSApplication.shared
            let lock = TouchBarLock(hasDisplay: { true }, present: { _ in false }, dismiss: { _ in
                XCTFail("The unsuccessful presentation left no bar to dismiss.")
                return false
            })

            XCTAssertEqual(lock.start(), .unavailable)
            XCTAssertTrue(lock.stop())
        }
    }
}
