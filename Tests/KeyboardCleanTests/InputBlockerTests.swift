import AppKit
import Carbon.HIToolbox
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

    func testCleaningInstallationNeverFallsBackToSessionTap() {
        for targets in [LockTargets.both, .keyboardOnly, .pointerOnly] {
            var attempts: [CGEventTapLocation] = []
            let installed = InputBlocker.installCleaningTap(for: targets, beforeAttempt: { true }) { events, location in
                XCTAssertEqual(events, InputBlocker.eventMask(for: targets))
                attempts.append(location)
                // Simulate a machine that would allow only the weaker fallback.
                return location == .cgSessionEventTap
            }
            XCTAssertFalse(installed)
            XCTAssertEqual(attempts, [.cghidEventTap])
        }
    }

    func testExpiredPreparationDoesNotAttemptTapInstallation() {
        XCTAssertFalse(InputBlocker.installCleaningTap(for: .both, beforeAttempt: { false }) { _, _ in
            XCTFail("Do not acquire hooks after the preparation deadline.")
            return true
        })
    }

    func testPartialOrPassiveTapCannotPassCoverageVerification() {
        for targets in [LockTargets.both, .keyboardOnly, .pointerOnly] {
            let events = InputBlocker.eventMask(for: targets)
            let required = InputBlocker.requiredMask(for: targets)
            var tap = CGEventTapInformation()
            tap.tappingProcess = getpid()
            tap.tapPoint = .cghidEventTap
            tap.options = .defaultTap
            tap.enabled = true
            tap.eventsOfInterest = events
            XCTAssertTrue(InputBlocker.hasRequiredCoverage(tap, events: required, at: .cghidEventTap))

            // Keys, media, core pointer events and HID gestures remain mandatory.
            // AppKit-only gesture kinds may be absent from a HID tap.
            for bitIndex in 0..<CGEventMask.bitWidth {
                let bit = CGEventMask(1) << bitIndex
                guard events & bit != 0 else { continue }
                tap.eventsOfInterest = events & ~bit
                XCTAssertEqual(InputBlocker.hasRequiredCoverage(tap, events: required, at: .cghidEventTap), required & bit == 0)
            }
            tap.eventsOfInterest = events
            tap.tapPoint = .cgSessionEventTap
            XCTAssertFalse(InputBlocker.hasRequiredCoverage(tap, events: required, at: .cghidEventTap))
            tap.tapPoint = .cghidEventTap
            tap.options = .listenOnly
            XCTAssertFalse(InputBlocker.hasRequiredCoverage(tap, events: required, at: .cghidEventTap))
            tap.options = .defaultTap
            tap.enabled = false
            XCTAssertFalse(InputBlocker.hasRequiredCoverage(tap, events: required, at: .cghidEventTap))
        }
    }

    func testActualMacOS27HIDMaskAllowsAppKitOnlyOmissionsButRequiresSystemControls() {
        // Captured from a signed, authorized HID tap on macOS 27.2.1. WindowServer
        // removed rotate (18), smartMagnify (32), pressure (34), and directTouch (37).
        var tap = CGEventTapInformation()
        tap.tappingProcess = getpid()
        tap.tapPoint = .cghidEventTap
        tap.options = .defaultTap
        tap.enabled = true
        tap.eventsOfInterest = 0xee585cfe
        let required = InputBlocker.requiredMask(for: .both)
        XCTAssertTrue(InputBlocker.hasRequiredCoverage(tap, events: required, at: .cghidEventTap))
        for type in [NSEvent.EventType.keyDown, .keyUp, .flagsChanged, .systemDefined,
                     .mouseMoved, .leftMouseDown, .rightMouseUp, .scrollWheel, .gesture, .magnify, .swipe] {
            var incomplete = tap
            incomplete.eventsOfInterest &= ~(CGEventMask(1) << type.rawValue)
            XCTAssertFalse(InputBlocker.hasRequiredCoverage(incomplete, events: required, at: .cghidEventTap), "\(type)")
        }
    }

    func testKeyboardTapSuppressesSpotlightModifiersFnAndRepeatedKeys() throws {
        for targets in [LockTargets.keyboardOnly, .both] {
            let blocker = InputBlocker()
            var session = CleaningSession(startedAt: 100, targets: targets)
            blocker.shouldSuppress = { session.receive($0, at: 101) }
            let key = try XCTUnwrap(CGEvent(keyboardEventSource: nil, virtualKey: CGKeyCode(kVK_Space), keyDown: true))
            key.flags = .maskCommand
            XCTAssertNil(blocker.handle(type: .keyDown, event: key))
            key.setIntegerValueField(.keyboardEventAutorepeat, value: 1)
            XCTAssertNil(blocker.handle(type: .keyDown, event: key))
            XCTAssertNil(blocker.handle(type: .keyUp, event: key))

            for flags in [CGEventFlags.maskCommand, .maskAlternate, .maskControl, .maskShift, .maskSecondaryFn, []] {
                key.flags = flags
                XCTAssertNil(blocker.handle(type: .flagsChanged, event: key))
            }
        }
    }

    func testMediaEjectAndAuxiliaryMouseEventsRespectSelectedTargets() throws {
        for targets in [LockTargets.keyboardOnly, .pointerOnly, .both] {
            let blocker = InputBlocker()
            var session = CleaningSession(startedAt: 100, targets: targets)
            blocker.shouldSuppress = { session.receive($0, at: 101) }
            blocker.suppressPointer = targets.includesPointer
            let type = try XCTUnwrap(CGEventType(rawValue: InputBlocker.systemDefinedType))
            for subtype: Int16 in [8, 10, 7, 6] {
                let event = try XCTUnwrap(NSEvent.otherEvent(
                    with: .systemDefined, location: .zero, modifierFlags: [], timestamp: 101,
                    windowNumber: 0, context: nil, subtype: subtype, data1: 0, data2: 0
                )?.cgEvent)
                let suppressed = blocker.handle(type: type, event: event) == nil
                let expected = subtype == 7 ? targets.includesPointer : [8, 10].contains(subtype) && targets.includesKeyboard
                XCTAssertEqual(suppressed, expected, "targets=\(targets), subtype=\(subtype)")
            }
        }
    }

    func testDisabledTapNotifiesOnceOutsideCallback() async throws {
        let delivered = expectation(description: "Disabled tap is reported")
        let blocker = InputBlocker()
        let event = try XCTUnwrap(CGEvent(source: nil))
        await MainActor.run {
            var calls = 0
            blocker.onDisabled = {
                calls += 1
                XCTAssertEqual(calls, 1)
                delivered.fulfill()
            }
            _ = blocker.handle(type: .tapDisabledByTimeout, event: event)
            _ = blocker.handle(type: .tapDisabledByUserInput, event: event)
            XCTAssertEqual(calls, 0, "Keep UI work outside the event callback.")
            XCTAssertFalse(blocker.isActive)
        }
        await fulfillment(of: [delivered], timeout: 2)
        await MainActor.run { blocker.stop() }
    }

    func testPendingDisabledNotificationCannotInterruptAfterStop() async throws {
        let flushed = expectation(description: "Pending main-queue work was drained")
        let blocker = InputBlocker()
        let event = try XCTUnwrap(CGEvent(source: nil))
        await MainActor.run {
            blocker.onDisabled = { XCTFail("A notification from an old tap must be discarded.") }
            _ = blocker.handle(type: .tapDisabledByTimeout, event: event)
            blocker.stop()
            DispatchQueue.main.async { flushed.fulfill() }
        }
        await fulfillment(of: [flushed], timeout: 2)
    }
}
