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
    }

    private var contact: Contact?
    private var firstLift: Lift?
    private var press: Press?
    private var heldUp: CGEvent?
    private var dragPoint: CGPoint?
    private(set) var deadline: TimeInterval?
    let window: TapDragWindow

    init(window: TapDragWindow) {
        self.window = window
    }

    // A missed end frame must never leave the left button down indefinitely.
    private static let idleTimeout: TimeInterval = 5
    private static let minimumTravel: CGFloat = 3

    mutating func reset(send: (CGEvent) -> Void) {
        let up = heldUp
        let point = dragPoint
        self = Self(window: window)
        if let up {
            if let point { up.location = point }
            send(up)
        }
    }

    mutating func expire(at now: TimeInterval, send: (CGEvent) -> Void) {
        if let deadline, now >= deadline { reset(send: send) }
    }

    mutating func touches(_ frame: [TrackpadTouch], at now: TimeInterval, send: (CGEvent) -> Void) {
        expire(at: now, send: send)
        guard !frame.isEmpty else {
            if dragPoint != nil { reset(send: send) }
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
                } else if heldUp != nil {
                    // The interval limits the landing, not how fast the user
                    // must move after landing. Allow a brief stationary hold.
                    deadline = now + 0.6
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
                // Also flush a motionless second tap before the OS dispatches
                // the next click in a double-click sequence.
                reset(send: send)
            }
            return
        }
        let start = finger.first.position
        guard now - finger.began <= 0.25, hypot(touch.position.x - start.x, touch.position.y - start.y) <= 0.04 else {
            reset(send: send)
            return
        }
        if touch.phase == .ended {
            contact = nil
            firstLift = Lift(time: now, device: touch.device)
            if heldUp != nil { deadline = now + window.seconds }
        }
    }

    /// Returns false only when retaining a copy of a native up for later delivery.
    mutating func filter(_ event: CGEvent, at now: TimeInterval, send: (CGEvent) -> Void) -> Bool {
        expire(at: now, send: send)
        switch event.type {
        case .leftMouseDown:
            if heldUp != nil || event.getIntegerValueField(.mouseEventClickState) != 1 {
                reset(send: send)
                return true
            }
            // A tap click can arrive just before or just after its touch-end
            // frame. Never arm from a mouse button alone.
            if let lift = firstLift, now - lift.time > window.seconds { reset(send: send) }
            if contact != nil || firstLift != nil {
                press = Press(time: now, location: event.location)
            }
        case .leftMouseUp:
            guard let press, heldUp == nil, now - press.time <= 0.10,
                  distance(press.location, event.location) < Self.minimumTravel,
                  event.getIntegerValueField(.mouseEventClickState) <= 1,
                  let copy = event.copy() else {
                reset(send: send)
                return true
            }
            if let lift = firstLift {
                guard now - lift.time <= window.seconds else {
                    reset(send: send)
                    return true
                }
                deadline = contact == nil ? lift.time + window.seconds : now + 0.6
            } else {
                // Some devices deliver both button events before the end
                // frame. Give that frame a short grace period only.
                guard contact != nil, now - press.time <= 0.035 else {
                    reset(send: send)
                    return true
                }
                deadline = now + 0.035
            }
            heldUp = copy
            return false
        case .mouseMoved, .leftMouseDragged:
            guard let up = heldUp else {
                if event.type == .leftMouseDragged { reset(send: send) }
                return true
            }
            guard contact != nil, firstLift != nil else {
                if distance(up.location, event.location) >= Self.minimumTravel { reset(send: send) }
                return true
            }
            if dragPoint == nil && distance(up.location, event.location) < Self.minimumTravel { return true }
            dragPoint = event.location
            deadline = now + Self.idleTimeout
            event.type = .leftMouseDragged
            event.setIntegerValueField(.mouseEventButtonNumber, value: 0)
            event.setIntegerValueField(.mouseEventNumber, value: up.getIntegerValueField(.mouseEventNumber))
            event.setIntegerValueField(.mouseEventClickState, value: 1)
            event.setDoubleValueField(.mouseEventPressure, value: 1)
            up.flags = event.flags
        default:
            // Scroll, another button or an interrupted stream.
            reset(send: send)
        }
        return true
    }

    private func distance(_ a: CGPoint, _ b: CGPoint) -> CGFloat {
        hypot(a.x - b.x, a.y - b.y)
    }
}
