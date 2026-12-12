import AppKit
import CoreGraphics

protocol MiddleClickMonitoring: AnyObject {
    func start() -> Bool
    func stop()
}

/// A passive session tap, independent of the HID filter used while cleaning.
/// All callbacks and start/stop operations run on the main run loop.
final class TrackpadMonitor: MiddleClickMonitoring {
    static let eventMask = CGEventMask(NSEvent.EventTypeMask.gesture.rawValue) |
        [CGEventType.leftMouseDown, .rightMouseDown, .otherMouseDown, .scrollWheel]
            .reduce(CGEventMask(0)) { $0 | (1 << $1.rawValue) }

    private var port: CFMachPort?
    private var source: CFRunLoopSource?
    private var recognizer = ThreeFingerTapRecognizer()

    func start() -> Bool {
        if let port, CFMachPortIsValid(port), CGEvent.tapIsEnabled(tap: port) { return true }
        stop()
        guard let port = CGEvent.tapCreate(
            tap: .cgSessionEventTap,
            place: .tailAppendEventTap,
            options: .listenOnly,
            eventsOfInterest: Self.eventMask,
            callback: { _, type, event, context in
                if let context {
                    Unmanaged<TrackpadMonitor>.fromOpaque(context)
                        .takeUnretainedValue().handle(type: type, event: event)
                }
                return Unmanaged.passUnretained(event)
            },
            userInfo: Unmanaged.passUnretained(self).toOpaque()
        ) else { return false }
        self.port = port
        guard let source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, port, 0) else {
            stop()
            return false
        }
        self.source = source
        CFRunLoopAddSource(CFRunLoopGetMain(), source, .commonModes)
        CGEvent.tapEnable(tap: port, enable: true)
        guard InputBlocker.installedTapContains(Self.eventMask, at: .cgSessionEventTap, options: .listenOnly) else {
            stop()
            return false
        }
        return true
    }

    func stop() {
        if let source { CFRunLoopRemoveSource(CFRunLoopGetMain(), source, .commonModes) }
        if let port { CFMachPortInvalidate(port) }
        port = nil
        source = nil
        recognizer = ThreeFingerTapRecognizer()
    }

    private func handle(type: CGEventType, event: CGEvent) {
        guard let port else { return }
        if type == .tapDisabledByTimeout || type == .tapDisabledByUserInput {
            recognizer = ThreeFingerTapRecognizer()
            CGEvent.tapEnable(tap: port, enable: true)
            return
        }
        // A physical click or scroll disqualifies the whole gesture. Never
        // rewrite a real mouse button, including clicks from an external mouse.
        guard type.rawValue == NSEvent.EventType.gesture.rawValue,
              let gesture = NSEvent(cgEvent: event), gesture.type == .gesture else {
            recognizer.cancel()
            return
        }
        let touches = gesture.allTouches().compactMap { touch -> ThreeFingerTapRecognizer.Touch? in
            guard touch.type == .indirect, let id = touch.identity as? NSObject else { return nil }
            return .init(id: id, device: touch.device as? NSObject,
                         phase: touch.phase, position: touch.normalizedPosition)
        }
        guard recognizer.process(touches, at: gesture.timestamp),
              NSEvent.pressedMouseButtons == 0, InputAccess.canControlInput,
              let point = CGEvent(source: nil)?.location else { return }
        MiddleClick.post(at: point)
    }

    deinit { stop() }
}

enum MiddleClick {
    static func post(at point: CGPoint, send: (CGEvent) -> Void = { $0.post(tap: .cghidEventTap) }) {
        // Create both before posting either, and always pair down/up at the same location.
        guard let down = CGEvent(mouseEventSource: nil, mouseType: .otherMouseDown,
                                 mouseCursorPosition: point, mouseButton: .center),
              let up = CGEvent(mouseEventSource: nil, mouseType: .otherMouseUp,
                               mouseCursorPosition: point, mouseButton: .center) else { return }
        down.setIntegerValueField(.mouseEventClickState, value: 1)
        up.setIntegerValueField(.mouseEventClickState, value: 1)
        send(down)
        send(up)
    }
}
