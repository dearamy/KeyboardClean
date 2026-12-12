import AppKit
import XCTest
@testable import KeyboardClean

final class TrackpadGesturesTests: XCTestCase {
    private var gestures = TrackpadGestures(middleClick: true, drag: .standard)
    private var releases: [CGEvent] = []

    private func frame(_ ids: [Int], _ phase: NSTouch.Phase, at time: TimeInterval) -> Bool {
        let touches = ids.map {
            TrackpadTouch(id: NSNumber(value: $0), device: nil, phase: phase,
                          position: CGPoint(x: CGFloat($0) / 5, y: 0.5))
        }
        return gestures.touches(touches, at: time, flags: []) { releases.append($0) }
    }

    private func pointer(_ type: CGEventType, at time: TimeInterval, x: CGFloat = 10) throws -> CGEvent {
        let event = try XCTUnwrap(CGEvent(mouseEventSource: nil, mouseType: type,
                                          mouseCursorPosition: CGPoint(x: x, y: 10), mouseButton: .left))
        event.setIntegerValueField(.mouseEventNumber, value: 5)
        event.setIntegerValueField(.mouseEventClickState, value: 1)
        let pass = gestures.filter(event, at: time) { releases.append($0) }
        XCTAssertEqual(pass, type != .leftMouseUp)
        return event
    }

    private func armDrag() throws {
        XCTAssertFalse(frame([1], .began, at: 1))
        XCTAssertFalse(frame([1], .ended, at: 1.04))
        _ = try pointer(.leftMouseDown, at: 1.05)
        _ = try pointer(.leftMouseUp, at: 1.06)
        XCTAssertFalse(frame([2], .began, at: 1.10))
    }

    func testDragCannotAlsoMiddleClickWhenTwoMoreFingersLand() throws {
        try armDrag()
        XCTAssertEqual(try pointer(.mouseMoved, at: 1.12, x: 15).type, .leftMouseDragged)
        XCTAssertFalse(frame([3, 4], .began, at: 1.14))
        XCTAssertEqual(releases.map(\.type), [.leftMouseUp])
        XCTAssertFalse(frame([2, 3, 4], .ended, at: 1.20))
        XCTAssertFalse(frame([2, 3, 4], .began, at: 1.7))
        XCTAssertTrue(frame([2, 3, 4], .ended, at: 1.8))
    }

    func testThreeFingerTapAfterSingleTapFlushesClickButStillFires() throws {
        try armDrag()
        XCTAssertEqual(try pointer(.mouseMoved, at: 1.12, x: 11).type, .mouseMoved)
        XCTAssertFalse(frame([3, 4], .began, at: 1.14))
        XCTAssertEqual(releases.map(\.type), [.leftMouseUp])
        XCTAssertTrue(frame([2, 3, 4], .ended, at: 1.20))
        XCTAssertNil(gestures.deadline)
    }

    func testResetClearsBothRecognizersAndReleasesAtMostOnce() throws {
        try armDrag()
        gestures.reset { releases.append($0) }
        gestures.expire(at: 2) { releases.append($0) }
        XCTAssertNil(gestures.deadline)
        XCTAssertEqual(releases.map(\.type), [.leftMouseUp])
        XCTAssertFalse(frame([1, 2, 3], .began, at: 3))
        gestures.reset { releases.append($0) }
        XCTAssertFalse(frame([1, 2, 3], .ended, at: 3.08))
        XCTAssertEqual(releases.count, 1)
    }
}
