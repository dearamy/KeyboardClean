import AppKit
import XCTest
@testable import KeyboardClean

final class TapDragRecognizerTests: XCTestCase {
    private var drag = TapDragRecognizer(window: .standard)
    private var released: [CGEvent] = []
    private let origin = CGPoint(x: -250, y: 128)

    private func contact(_ phase: NSTouch.Phase, id: Int = 1, device: Int = 1,
                         x: CGFloat = 0.4) -> TrackpadTouch {
        .init(id: NSNumber(value: id), device: NSNumber(value: device),
              phase: phase, position: CGPoint(x: x, y: 0.5))
    }

    private func touch(_ phase: NSTouch.Phase, _ time: TimeInterval, id: Int = 1, device: Int = 1) {
        drag.touches([contact(phase, id: id, device: device)], at: time) { released.append($0) }
    }

    @discardableResult
    private func mouse(_ type: CGEventType, _ time: TimeInterval, dx: CGFloat = 0,
                       count: Int64 = 1, number: Int64 = 37, pass: Bool = true,
                       file: StaticString = #filePath, line: UInt = #line) -> CGEvent {
        let point = CGPoint(x: origin.x + dx, y: origin.y)
        let event = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: point, mouseButton: .left)!
        event.setIntegerValueField(.mouseEventClickState, value: count)
        event.setIntegerValueField(.mouseEventNumber, value: number)
        event.flags = .maskAlternate
        let result = drag.filter(event, at: time) { released.append($0) }
        XCTAssertEqual(result, pass, file: file, line: line)
        return event
    }

    private func firstTap() {
        touch(.began, 0)
        touch(.ended, 0.04)
        mouse(.leftMouseDown, 0.042)
        mouse(.leftMouseUp, 0.045, pass: false)
    }

    private func startDrag() {
        firstTap()
        touch(.began, 0.12, id: 2)
        let move = mouse(.mouseMoved, 0.14, dx: 6)
        XCTAssertEqual(move.type, .leftMouseDragged)
        XCTAssertEqual(move.getIntegerValueField(.mouseEventNumber), 37)
        XCTAssertTrue(released.isEmpty)
    }

    func testSingleTapReleasesExactlyOnceAtConfiguredDeadline() {
        firstTap()
        drag.expire(at: 0.189) { released.append($0) }
        XCTAssertTrue(released.isEmpty)
        drag.expire(at: 0.191) { released.append($0) }
        drag.expire(at: 2) { released.append($0) }
        XCTAssertEqual(released.map(\.type), [.leftMouseUp])
        XCTAssertEqual(released.first?.location, origin)
        XCTAssertNil(drag.deadline)
    }

    func testLongDragEndsOnLiftAtLastPointerPosition() {
        startDrag()
        XCTAssertEqual(mouse(.mouseMoved, 2, dx: 70).type, .leftMouseDragged)
        XCTAssertEqual(mouse(.mouseMoved, 4, dx: 220).type, .leftMouseDragged)
        XCTAssertTrue(released.isEmpty)
        touch(.ended, 4.02, id: 2)
        XCTAssertEqual(released.map(\.type), [.leftMouseUp])
        XCTAssertEqual(released.first?.location, CGPoint(x: origin.x + 220, y: origin.y))
        XCTAssertEqual(released.first?.flags, .maskAlternate)
        XCTAssertNil(drag.deadline)
        XCTAssertEqual(mouse(.mouseMoved, 4.03, dx: 221).type, .mouseMoved)
    }

    func testDoubleTapWithoutMotionPreservesBothNativeClicks() {
        firstTap()
        touch(.began, 0.1, id: 2)
        XCTAssertEqual(mouse(.mouseMoved, 0.12, dx: 1).type, .mouseMoved)
        touch(.ended, 0.13, id: 2)
        XCTAssertEqual(released.map(\.type), [.leftMouseUp])
        for count: Int64 in [2, 3] {
            let down = mouse(.leftMouseDown, 0.14, count: count)
            XCTAssertEqual(down.getIntegerValueField(.mouseEventClickState), count)
            mouse(.leftMouseUp, 0.15, count: count)
        }
        XCTAssertNil(drag.deadline)
    }

    func testNativeButtonEventsCanPrecedeLiftOrFollowSecondContact() {
        for early in [true, false] {
            touch(.began, 1)
            if early {
                mouse(.leftMouseDown, 1.03)
                mouse(.leftMouseUp, 1.04, pass: false)
            }
            touch(.ended, 1.05)
            touch(.began, 1.1)
            if !early {
                mouse(.leftMouseDown, 1.11)
                mouse(.leftMouseUp, 1.12, pass: false)
            }
            XCTAssertEqual(mouse(.mouseMoved, 1.14, dx: 12).type, .leftMouseDragged)
            touch(.ended, 1.18)
        }
        XCTAssertEqual(released.count, 2)
    }

    func testLandingWithinWindowCanMoveAfterOriginalDeadline() {
        drag = TapDragRecognizer(window: TapDragWindow(milliseconds: 300))
        firstTap()
        touch(.began, 0.30)
        XCTAssertEqual(mouse(.mouseMoved, 0.49, dx: 15).type, .leftMouseDragged)
        touch(.ended, 0.5)
        XCTAssertEqual(released.count, 1)
    }

    func testLateOrDifferentDeviceCannotStartDrag() {
        for (time, device) in [(0.21, 1), (0.12, 2)] {
            firstTap()
            touch(.began, time, device: device)
            XCTAssertEqual(mouse(.mouseMoved, 0.24, dx: 20).type, .mouseMoved)
            drag.reset { released.append($0) }
        }
        XCTAssertEqual(released.count, 2)
    }

    func testMouseClicksAndPhysicalDragAreUntouched() {
        mouse(.leftMouseDown, 1)
        mouse(.leftMouseUp, 1.05)
        touch(.began, 2)
        mouse(.leftMouseDown, 2.03)
        XCTAssertEqual(mouse(.leftMouseDragged, 2.05, dx: 30).type, .leftMouseDragged)
        mouse(.leftMouseUp, 2.14, dx: 30)
        touch(.ended, 2.15)
        XCTAssertTrue(released.isEmpty)
        XCTAssertNil(drag.deadline)
    }

    func testUnmatchedMouseUpIsNotHeldOrTurnedIntoADrag() {
        touch(.began, 1)
        touch(.ended, 1.05)
        mouse(.leftMouseDown, 1.06, number: 41)
        mouse(.leftMouseUp, 1.07, number: 42)
        touch(.began, 1.12)
        XCTAssertEqual(mouse(.mouseMoved, 1.13, dx: 20).type, .mouseMoved)
        XCTAssertNil(drag.deadline)
        XCTAssertTrue(released.isEmpty)
    }

    func testLongRestDoesNotDelayAnUnrelatedQuickMouseClick() {
        touch(.began, 1)
        mouse(.leftMouseDown, 2)
        mouse(.leftMouseUp, 2.02)
        XCTAssertNil(drag.deadline)
        XCTAssertTrue(released.isEmpty)
    }

    func testMouseMotionCannotRenewADragAfterMissingFingerLift() {
        startDrag()
        mouse(.mouseMoved, 3, dx: 20)
        mouse(.mouseMoved, 5, dx: 50)
        XCTAssertEqual(mouse(.mouseMoved, 5.2, dx: 65).type, .mouseMoved)
        XCTAssertEqual(released.map(\.type), [.leftMouseUp])
        XCTAssertEqual(released.first?.location, CGPoint(x: origin.x + 50, y: origin.y))
        XCTAssertNil(drag.deadline)
    }

    func testMatchingFingerCanKeepALongDragActiveWhilePointerIsStationary() {
        startDrag()
        touch(.stationary, 4, id: 2)
        touch(.moved, 7, id: 2)
        XCTAssertTrue(released.isEmpty)
        XCTAssertEqual(mouse(.mouseMoved, 7.2, dx: 30).type, .leftMouseDragged)
        touch(.ended, 7.3, id: 2)
        XCTAssertEqual(released.map(\.type), [.leftMouseUp])
    }

    func testDuplicateUpForSameClickIsDeliveredOnlyOnce() {
        firstTap()
        mouse(.leftMouseUp, 0.07)
        XCTAssertTrue(released.isEmpty, "The original up is already passing through")
        XCTAssertNil(drag.deadline)
    }

    func testDifferentNativeDragReleasesPendingTapAndKeepsItsOwnNumber() {
        startDrag()
        let physical = mouse(.leftMouseDragged, 0.2, dx: 70, number: 55)
        XCTAssertEqual(physical.getIntegerValueField(.mouseEventNumber), 55)
        XCTAssertEqual(released.first?.getIntegerValueField(.mouseEventNumber), 37)
        XCTAssertNil(drag.deadline)
    }

    func testModifierChangesAfterLastMoveReachDragRelease() {
        startDrag()
        drag.touches([contact(.ended, id: 2)], at: 0.18, flags: .maskShift) { released.append($0) }
        XCTAssertEqual(released.first?.flags, .maskShift)
    }

    func testTapsWithoutNativeClickNeverSynthesizeButtonPresses() {
        touch(.began, 0)
        touch(.ended, 0.05)
        touch(.began, 0.12)
        XCTAssertEqual(mouse(.mouseMoved, 0.15, dx: 25).type, .mouseMoved)
        touch(.ended, 0.19)
        XCTAssertTrue(released.isEmpty)
        XCTAssertNil(drag.deadline)
    }

    func testInterruptionsReleaseOnceAndDoNotConvertSubsequentMoves() {
        for interruption in 0...7 {
            startDrag()
            switch interruption {
            case 0: touch(.cancelled, 0.16, id: 2)
            case 1: touch(.began, 0.16, id: 3)
            case 2: mouse(.rightMouseDown, 0.16)
            case 3: mouse(.leftMouseDown, 0.16)
            case 4: drag.expire(at: 6) { released.append($0) }
            case 5:
                let scroll = CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: 10, wheel2: 0, wheel3: 0)!
                XCTAssertTrue(drag.filter(scroll, at: 0.16) { released.append($0) })
            case 6: drag.touches([], at: 0.16) { released.append($0) }
            default: drag.reset { released.append($0) }
            }
            XCTAssertEqual(released.map(\.type), [.leftMouseUp])
            XCTAssertEqual(mouse(.mouseMoved, 6.1, dx: 10).type, .mouseMoved)
            drag.reset { released.append($0) }
            XCTAssertEqual(released.count, 1)
            released.removeAll()
        }
    }

    func testDragMonitorDoesNotRequestKeyboardEvents() {
        for type in [CGEventType.keyDown, .keyUp, .flagsChanged] {
            XCTAssertEqual(TrackpadMonitor.dragMask & (1 << type.rawValue), 0)
        }
        for type in [CGEventType.leftMouseUp, .leftMouseDown, .mouseMoved, .leftMouseDragged, .scrollWheel] {
            XCTAssertNotEqual(TrackpadMonitor.dragMask & (1 << type.rawValue), 0)
        }
    }
}
