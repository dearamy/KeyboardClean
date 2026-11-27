import AppKit
import CoreGraphics
import XCTest
@testable import KeyboardClean

final class InputBlockerTests: XCTestCase {
    func testTrackpadAndMouseEventsAreRequestedOnlyWhenPointerLocked() {
        let keyboardOnly = InputBlocker.eventMask(for: .keyboardOnly)
        let pointerOnly = InputBlocker.eventMask(for: .pointerOnly)
        let combined = InputBlocker.eventMask(for: .both)

        for event in [NSEvent.EventType.mouseMoved, .leftMouseDown, .rightMouseUp, .otherMouseDragged,
                      .scrollWheel, .swipe, .magnify, .pressure] {
            let bit = CGEventMask(1) << event.rawValue
            XCTAssertEqual(keyboardOnly & bit, 0, "\(event)")
            XCTAssertEqual(pointerOnly & bit, bit, "\(event)")
            XCTAssertEqual(combined & bit, bit, "\(event)")
            XCTAssertTrue(InputBlocker.isPointerEvent(rawType: UInt32(event.rawValue)), "\(event)")
        }
        let keyDown = CGEventMask(1) << CGEventType.keyDown.rawValue
        XCTAssertEqual(keyboardOnly & keyDown, keyDown)
        XCTAssertEqual(pointerOnly & keyDown, keyDown)
        XCTAssertEqual(combined & keyDown, keyDown)
    }

    func testSystemEventsDistinguishMouseButtonsFromMediaAndOtherEvents() {
        let type = InputBlocker.systemDefinedType
        XCTAssertTrue(InputBlocker.isPointerEvent(rawType: type, subtype: 7))
        XCTAssertFalse(InputBlocker.isPointerEvent(rawType: type, subtype: 8))
        XCTAssertFalse(InputBlocker.isPointerEvent(rawType: type, subtype: 6))
        XCTAssertFalse(InputBlocker.isPointerEvent(rawType: CGEventType.keyDown.rawValue))
    }
}
