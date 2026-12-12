import AppKit

struct TrackpadTouch {
    let id: NSObject
    let device: NSObject?
    let phase: NSTouch.Phase
    let position: CGPoint
}

/// Gesture events can report only the contacts that changed. Keep identities
/// until their explicit end, including when the three fingers lift separately.
struct ThreeFingerTapRecognizer {
    typealias Touch = TrackpadTouch

    private static let landingWindow = 0.09
    private static let maximumDuration = 0.25
    private static let maximumTravel: CGFloat = 0.035
    private static let rearmInterval = 0.30

    private var origins: [NSObject: CGPoint] = [:]
    private var device: NSObject?
    private var startedAt: TimeInterval = 0
    private var lastFrame: TimeInterval = 0
    private var lastClick: TimeInterval = -.infinity
    private var reachedThree = false
    private var lifting = false
    private var rejected = false

    mutating func cancel() {
        rejected = true
    }

    mutating func process(_ touches: [Touch], at time: TimeInterval) -> Bool {
        guard let first = touches.first else { return false }
        // Recover from a missed lift without ever treating a timeout as a tap.
        if time - lastFrame > Self.maximumDuration || time < lastFrame {
            origins.removeAll(keepingCapacity: true)
        }
        lastFrame = time
        if origins.isEmpty {
            startedAt = time
            device = first.device
            reachedThree = false
            lifting = false
            rejected = false
        }
        let elapsed = time - startedAt
        if elapsed > Self.maximumDuration { cancel() }

        // A frame containing both a landing and a lift can be a finger
        // replacement. It does not prove that three fingers overlapped.
        let ending = touches.contains { $0.phase == .ended || $0.phase == .cancelled }
        for touch in touches where touch.phase == .began {
            if ending || lifting || elapsed > Self.landingWindow || origins[touch.id] != nil { cancel() }
            origins[touch.id] = touch.position
        }
        if origins.count > 3 { cancel() }
        if origins.count == 3 { reachedThree = true }

        for touch in touches {
            guard let origin = origins[touch.id] else {
                cancel()
                continue
            }
            if touch.device != device || touch.phase == .cancelled ||
                hypot(touch.position.x - origin.x, touch.position.y - origin.y) > Self.maximumTravel {
                cancel()
            }
            if touch.phase == .ended || touch.phase == .cancelled {
                origins.removeValue(forKey: touch.id)
                lifting = true
            }
        }

        guard origins.isEmpty, reachedThree, !rejected, time - lastClick >= Self.rearmInterval else {
            return false
        }
        lastClick = time
        return true
    }
}
