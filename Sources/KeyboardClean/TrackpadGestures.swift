import AppKit

struct TrackpadTouch {
    let id: NSObject
    let device: NSObject?
    let phase: NSTouch.Phase
    let position: CGPoint
}

/// Routes both gestures through one ordered stream, independently of the
/// system tap and run loop. A movement claimed by a drag cancels middle click.
struct TrackpadGestures {
    private var middle: ThreeFingerTapRecognizer?
    private var drag: TapDragRecognizer?

    var middleClickEnabled: Bool { middle != nil }
    var dragWindow: TapDragWindow? { drag?.window }
    var deadline: TimeInterval? { drag?.deadline }

    init(middleClick: Bool = false, drag: TapDragWindow? = nil) {
        middle = middleClick ? ThreeFingerTapRecognizer() : nil
        self.drag = drag.map(TapDragRecognizer.init)
    }

    mutating func filter(_ event: CGEvent, at time: TimeInterval, send: (CGEvent) -> Void) -> Bool {
        let pass = drag?.filter(event, at: time, send: send) ?? true
        // Inspect the resulting type. A mouseMoved can now be a leftMouseDragged.
        if event.type != .mouseMoved && event.type != .leftMouseUp { middle?.cancel() }
        return pass
    }

    mutating func touches(_ touches: [TrackpadTouch], at time: TimeInterval,
                          flags: CGEventFlags, send: (CGEvent) -> Void) -> Bool {
        drag?.touches(touches, at: time, flags: flags, send: send)
        return middle?.process(touches, at: time) ?? false
    }

    mutating func expire(at time: TimeInterval, send: (CGEvent) -> Void) {
        drag?.expire(at: time, send: send)
    }

    mutating func reset(send: (CGEvent) -> Void) {
        drag?.reset(send: send)
        if middle != nil { middle = ThreeFingerTapRecognizer() }
    }
}
