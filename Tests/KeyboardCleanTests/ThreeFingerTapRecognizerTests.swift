import AppKit
import XCTest
@testable import KeyboardClean

final class ThreeFingerTapRecognizerTests: XCTestCase {
    private typealias Touch = ThreeFingerTapRecognizer.Touch
    private var recognizer = ThreeFingerTapRecognizer()

    private func touch(_ id: Int, _ phase: NSTouch.Phase, offset: CGFloat = 0, device: Int = 1) -> Touch {
        Touch(id: NSNumber(value: id), device: NSNumber(value: device), phase: phase,
              position: CGPoint(x: CGFloat(id) * 0.2 + offset, y: 0.5))
    }

    private func frame(_ phase: NSTouch.Phase, count: Int = 3) -> [Touch] {
        (1...count).map { touch($0, phase) }
    }

    private func tap(at time: TimeInterval, count: Int = 3, duration: TimeInterval = 0.12) -> Bool {
        XCTAssertFalse(recognizer.process(frame(.began, count: count), at: time))
        return recognizer.process(frame(.ended, count: count), at: time + duration)
    }

    func testIncrementalFramesAndStaggeredLiftsFireOnlyOnFinalRelease() {
        XCTAssertFalse(recognizer.process([touch(1, .began)], at: 1))
        XCTAssertFalse(recognizer.process([touch(2, .began), touch(3, .began)], at: 1.06))
        XCTAssertFalse(recognizer.process([touch(1, .stationary), touch(2, .moved, offset: 0.01)], at: 1.1))
        XCTAssertFalse(recognizer.process([touch(3, .ended)], at: 1.12))
        XCTAssertTrue(recognizer.process([touch(1, .ended), touch(2, .ended)], at: 1.15))
        XCTAssertFalse(recognizer.process(frame(.ended), at: 1.16))
    }

    func testWrongCountHoldAndLateThirdFingerDoNotClick() {
        for count in [1, 2, 4] {
            XCTAssertFalse(tap(at: Double(count), count: count))
        }
        XCTAssertFalse(tap(at: 5, duration: 0.31))
        XCTAssertFalse(recognizer.process(frame(.began, count: 2), at: 6))
        XCTAssertFalse(recognizer.process([touch(3, .began)], at: 6.12))
        XCTAssertFalse(recognizer.process(frame(.ended), at: 6.18))
    }

    func testSwipeThatReturnsToStartAndOpposingPinchRemainRejected() {
        XCTAssertFalse(recognizer.process(frame(.began), at: 1))
        XCTAssertFalse(recognizer.process([touch(1, .moved, offset: 0.08),
                                           touch(3, .moved, offset: -0.08)], at: 1.04))
        XCTAssertFalse(recognizer.process(frame(.moved), at: 1.08))
        XCTAssertFalse(recognizer.process(frame(.ended), at: 1.12))
        XCTAssertTrue(tap(at: 2))
    }

    func testPhysicalClickScrollOrCancellationInvalidatesWholeGesture() {
        XCTAssertFalse(recognizer.process(frame(.began), at: 1))
        recognizer.cancel()
        XCTAssertFalse(recognizer.process(frame(.ended), at: 1.1))
        XCTAssertFalse(recognizer.process(frame(.began), at: 2))
        XCTAssertFalse(recognizer.process([touch(3, .cancelled)], at: 2.05))
        XCTAssertFalse(recognizer.process(frame(.ended, count: 2), at: 2.1))
        XCTAssertTrue(tap(at: 3))
    }

    func testFourthFingerAndMixedDevicesCannotCompleteTap() {
        XCTAssertFalse(recognizer.process(frame(.began), at: 1))
        XCTAssertFalse(recognizer.process([touch(4, .began), touch(1, .ended)], at: 1.03))
        XCTAssertFalse(recognizer.process([touch(4, .ended), touch(2, .ended), touch(3, .ended)], at: 1.14))
        XCTAssertFalse(recognizer.process(frame(.began, count: 2) + [touch(3, .began, device: 2)], at: 2))
        XCTAssertFalse(recognizer.process(frame(.ended, count: 2) + [touch(3, .ended, device: 2)], at: 2.1))
    }

    func testSwappingOneOfTwoFingersInTheSameFrameDoesNotMakeThree() {
        XCTAssertFalse(recognizer.process(frame(.began, count: 2), at: 1))
        XCTAssertFalse(recognizer.process([touch(1, .ended), touch(3, .began)], at: 1.04))
        XCTAssertFalse(recognizer.process([touch(2, .ended), touch(3, .ended)], at: 1.12))
    }

    func testLostLiftRecoversAndBouncingReleaseDoesNotRepeatClick() {
        XCTAssertFalse(recognizer.process(frame(.began), at: 1))
        XCTAssertTrue(tap(at: 2))
        XCTAssertFalse(tap(at: 2.16))
        XCTAssertTrue(tap(at: 2.5))
    }

    func testMonitorRequestsGesturesAndCancellationEventsWithoutKeys() {
        let mask = TrackpadMonitor.eventMask
        XCTAssertNotEqual(mask & NSEvent.EventTypeMask.gesture.rawValue, 0)
        for type in [CGEventType.leftMouseDown, .rightMouseDown, .otherMouseDown, .scrollWheel] {
            XCTAssertNotEqual(mask & (1 << type.rawValue), 0)
        }
        for type in [CGEventType.keyDown, .keyUp, .flagsChanged, .mouseMoved] {
            XCTAssertEqual(mask & (1 << type.rawValue), 0)
        }
    }

    func testMiddleButtonPairUsesSameQuartzLocationOnSecondaryDisplay() {
        var events: [CGEvent] = []
        let point = CGPoint(x: -160, y: 315)
        MiddleClick.post(at: point) { events.append($0) }
        XCTAssertEqual(events.map(\.type), [.otherMouseDown, .otherMouseUp])
        for event in events {
            XCTAssertEqual(event.location, point)
            XCTAssertEqual(event.getIntegerValueField(.mouseEventButtonNumber), 2)
            XCTAssertEqual(event.getIntegerValueField(.mouseEventClickState), 1)
        }
    }
}
