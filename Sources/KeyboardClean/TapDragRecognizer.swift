import AppKit

/// Let macOS decide which contacts are clicks. Only defer a matched tap's up
/// event. The original down, native click counts and physical drags pass through.
struct TapDragRecognizer {
    private struct Contact {
        let first: TrackpadTouch
        let began: TimeInterval
    }

    private struct Lift {
        let time: TimeInterval
        let device: NSObject?
    }

    private struct Press {
        let time: TimeInterval
        let location: CGPoint
        let number: Int64
    }

    /// Own the original release and its deadline together. A pending click
    /// cannot exist without a release deadline, even if a touch frame is lost.
    private struct PendingRelease {
        let event: CGEvent
        var deadline: TimeInterval
        var dragging = false
    }

    private var contact: Contact?
    private var firstLift: Lift?
    private var press: Press?
    private var release: PendingRelease?
    var deadline: TimeInterval? { release?.deadline }
    private var isDragging: Bool { release?.dragging == true }
    let window: TapDragWindow

    init(window: TapDragWindow) {
        self.window = window
    }

    private static let maximumTapDuration: TimeInterval = 0.25
    private static let maximumClickDuration: TimeInterval = 0.10
    private static let earlyUpGrace: TimeInterval = 0.035
    private static let dragStartTimeout: TimeInterval = 0.6
    private static let idleTimeout: TimeInterval = 5
    private static let minimumTravel: CGFloat = 3

    mutating func reset(send: (CGEvent) -> Void) {
        let up = release?.event
        self = Self(window: window)
        if let up { send(up) }
    }

    mutating func expire(at now: TimeInterval, send: (CGEvent) -> Void) {
        if let deadline, now >= deadline { reset(send: send) }
    }

    mutating func touches(_ frame: [TrackpadTouch], at now: TimeInterval,
                          flags: CGEventFlags? = nil, send: (CGEvent) -> Void) {
        expire(at: now, send: send)
        guard !frame.isEmpty else {
            if isDragging { reset(send: send) }
            return
        }
        guard frame.count == 1, let touch = frame.first, touch.phase != .cancelled else {
            reset(send: send)
            return
        }
        if touch.phase == .began {
            if contact != nil {
                // More than one finger, or an incomplete stream.
                reset(send: send)
                return
            }
            if let lift = firstLift {
                if now - lift.time > window.seconds || touch.device != lift.device {
                    reset(send: send)
                } else {
                    // The interval limits the landing, not how fast the user
                    // must move after landing. Allow a brief stationary hold.
                    release?.deadline = now + Self.dragStartTimeout
                }
            }
            contact = Contact(first: touch, began: now)
            return
        }
        guard let finger = contact, touch.id == finger.first.id, touch.device == finger.first.device else {
            reset(send: send)
            return
        }
        if firstLift != nil {
            if touch.phase == .ended {
                if isDragging, let flags { release?.event.flags = flags }
                // Also flush a motionless second tap before the OS dispatches
                // the next click in a double-click sequence.
                reset(send: send)
            } else if isDragging {
                // Only a frame from the dragging finger proves it is still
                // down. Mouse movement may come from another device.
                release?.deadline = now + Self.idleTimeout
            }
            return
        }
        let start = finger.first.position
        guard now - finger.began <= Self.maximumTapDuration,
              hypot(touch.position.x - start.x, touch.position.y - start.y) <= 0.04 else {
            reset(send: send)
            return
        }
        if touch.phase == .ended {
            contact = nil
            firstLift = Lift(time: now, device: touch.device)
            release?.deadline = now + window.seconds
        }
    }

    /// Returns false only when retaining a copy of a native up for later delivery.
    mutating func filter(_ event: CGEvent, at now: TimeInterval, send: (CGEvent) -> Void) -> Bool {
        expire(at: now, send: send)
        switch event.type {
        case .leftMouseDown:
            // A tap click can arrive just before or just after its touch-end
            // frame. Never arm from a mouse button alone.
            guard release == nil, event.getIntegerValueField(.mouseEventClickState) == 1,
                  canMatchClick(at: now) else {
                reset(send: send)
                return true
            }
            press = Press(time: now, location: event.location, number: event.getIntegerValueField(.mouseEventNumber))
        case .leftMouseUp:
            if release?.event.getIntegerValueField(.mouseEventNumber) == event.getIntegerValueField(.mouseEventNumber) {
                // The native release will pass through. Don't also post its copy.
                release = nil
            }
            guard let pending = matchRelease(event, at: now) else {
                reset(send: send)
                return true
            }
            press = nil
            release = pending
            return false
        case .mouseMoved, .leftMouseDragged:
            handleMotion(event, at: now, send: send)
        default:
            // Scroll, another button or an interrupted stream.
            reset(send: send)
        }
        return true
    }

    private func canMatchClick(at now: TimeInterval) -> Bool {
        if let lift = firstLift { return now - lift.time <= window.seconds }
        guard let contact else { return false }
        return now - contact.began <= Self.maximumTapDuration
    }

    private func matchRelease(_ event: CGEvent, at now: TimeInterval) -> PendingRelease? {
        guard let press, canMatchClick(at: now),
              press.number == event.getIntegerValueField(.mouseEventNumber),
              now - press.time <= Self.maximumClickDuration,
              distance(press.location, event.location) < Self.minimumTravel,
              event.getIntegerValueField(.mouseEventClickState) <= 1,
              let copy = event.copy() else { return nil }
        if let lift = firstLift {
            let deadline = contact == nil ? lift.time + window.seconds : now + Self.dragStartTimeout
            return PendingRelease(event: copy, deadline: deadline)
        }
        // Some devices deliver both button events before the end frame.
        guard now - press.time <= Self.earlyUpGrace else { return nil }
        return PendingRelease(event: copy, deadline: now + Self.earlyUpGrace)
    }

    private mutating func handleMotion(_ event: CGEvent, at now: TimeInterval, send: (CGEvent) -> Void) {
        guard let up = release?.event else {
            if event.type == .leftMouseDragged { reset(send: send) }
            return
        }
        let number = up.getIntegerValueField(.mouseEventNumber)
        if event.type == .leftMouseDragged && event.getIntegerValueField(.mouseEventNumber) != number {
            reset(send: send)
            return
        }
        if !isDragging {
            guard distance(up.location, event.location) >= Self.minimumTravel else { return }
            guard contact != nil, firstLift != nil else {
                reset(send: send)
                return
            }
            release?.dragging = true
            release?.deadline = now + Self.idleTimeout
        }
        event.type = .leftMouseDragged
        event.setIntegerValueField(.mouseEventButtonNumber, value: 0)
        event.setIntegerValueField(.mouseEventNumber, value: number)
        event.setIntegerValueField(.mouseEventClickState, value: 1)
        event.setDoubleValueField(.mouseEventPressure, value: 1)
        up.location = event.location
        up.flags = event.flags
    }

    private func distance(_ a: CGPoint, _ b: CGPoint) -> CGFloat {
        hypot(a.x - b.x, a.y - b.y)
    }
}
