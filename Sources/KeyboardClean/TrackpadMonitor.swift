import AppKit
import CoreGraphics

protocol TrackpadMonitoring: AnyObject {
    func start(middleClick: Bool, drag: TapDragWindow?) -> Bool
    func stop()
}

/// A session tap independent of the HID filter used while cleaning. Middle
/// click alone is passive. Only tap-drag needs to edit pointer events.
/// All callbacks and start/stop operations run on the main run loop.
final class TrackpadMonitor: TrackpadMonitoring {
    static let eventMask = CGEventMask(NSEvent.EventTypeMask.gesture.rawValue) |
        [CGEventType.leftMouseDown, .rightMouseDown, .otherMouseDown, .scrollWheel]
            .reduce(CGEventMask(0)) { $0 | (1 << $1.rawValue) }
    static let dragMask = eventMask | [CGEventType.leftMouseUp, .mouseMoved, .leftMouseDragged]
        .reduce(CGEventMask(0)) { $0 | (1 << $1.rawValue) }
    private static let releaseTag: Int64 = 0x4B43546170447267

    private var port: CFMachPort?
    private var source: CFRunLoopSource?
    private var recognizer = ThreeFingerTapRecognizer()
    private var middleClickEnabled = false
    private var dragRecognizer: TapDragRecognizer?
    private var releaseTimer: Timer?

    func start(middleClick: Bool, drag: TapDragWindow?) -> Bool {
        if let port, CFMachPortIsValid(port), CGEvent.tapIsEnabled(tap: port),
           middleClickEnabled == middleClick, dragRecognizer?.window == drag { return true }
        stop()
        guard middleClick || drag != nil else { return false }
        let mask = drag == nil ? Self.eventMask : Self.dragMask
        let options: CGEventTapOptions = drag == nil ? .listenOnly : .defaultTap
        guard let port = CGEvent.tapCreate(
            tap: .cgSessionEventTap,
            place: .tailAppendEventTap,
            options: options,
            eventsOfInterest: mask,
            callback: { proxy, type, event, context in
                guard let context else { return Unmanaged.passUnretained(event) }
                let monitor = Unmanaged<TrackpadMonitor>.fromOpaque(context).takeUnretainedValue()
                return monitor.handle(proxy: proxy, type: type, event: event) ? Unmanaged.passUnretained(event) : nil
            },
            userInfo: Unmanaged.passUnretained(self).toOpaque()
        ) else { return false }
        self.port = port
        middleClickEnabled = middleClick
        dragRecognizer = drag.map { TapDragRecognizer(window: $0) }
        guard let source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, port, 0) else {
            stop()
            return false
        }
        self.source = source
        CFRunLoopAddSource(CFRunLoopGetMain(), source, .commonModes)
        CGEvent.tapEnable(tap: port, enable: true)
        guard InputBlocker.installedTapContains(mask, at: .cgSessionEventTap, options: options) else {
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
        endDrag()
        dragRecognizer = nil
        middleClickEnabled = false
        recognizer = ThreeFingerTapRecognizer()
    }

    private func endDrag() {
        releaseTimer?.invalidate()
        releaseTimer = nil
        dragRecognizer?.reset { Self.release($0, proxy: nil) }
    }

    private static func release(_ up: CGEvent, proxy: CGEventTapProxy?) {
        up.setIntegerValueField(.eventSourceUserData, value: releaseTag)
        up.timestamp = DispatchTime.now().uptimeNanoseconds
        if let proxy {
            // Keep the delayed up ahead of a subsequent native down.
            up.tapPostEvent(proxy)
        } else {
            up.post(tap: .cgSessionEventTap)
        }
    }

    private func scheduleRelease() {
        guard let deadline = dragRecognizer?.deadline else {
            releaseTimer?.invalidate()
            releaseTimer = nil
            return
        }
        // Reuse the timer during motion. If a second touch extends the deadline,
        // the original timer just rechecks it and arms the next one.
        guard releaseTimer == nil else { return }
        let delay = max(0, deadline - ProcessInfo.processInfo.systemUptime)
        let timer = Timer(timeInterval: delay, repeats: false) { [weak self] _ in
            guard let self else { return }
            self.releaseTimer = nil
            self.dragRecognizer?.expire(at: ProcessInfo.processInfo.systemUptime) {
                Self.release($0, proxy: nil)
            }
            self.scheduleRelease()
        }
        releaseTimer = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    private func handle(proxy: CGEventTapProxy, type: CGEventType, event: CGEvent) -> Bool {
        guard let port else { return true }
        if type == .tapDisabledByTimeout || type == .tapDisabledByUserInput {
            endDrag()
            recognizer = ThreeFingerTapRecognizer()
            CGEvent.tapEnable(tap: port, enable: true)
            return true
        }
        if type == .leftMouseUp, event.getIntegerValueField(.eventSourceUserData) == Self.releaseTag {
            return true
        }
        let now = ProcessInfo.processInfo.systemUptime
        let send: (CGEvent) -> Void = { Self.release($0, proxy: proxy) }
        guard type.rawValue == NSEvent.EventType.gesture.rawValue,
              let gesture = NSEvent(cgEvent: event), gesture.type == .gesture else {
            if type != .mouseMoved && type != .leftMouseUp { recognizer.cancel() }
            guard dragRecognizer != nil else { return true }
            let pass = dragRecognizer?.filter(event, at: now, send: send) ?? true
            scheduleRelease()
            return pass
        }
        let touches = gesture.allTouches().compactMap { touch -> TrackpadTouch? in
            guard touch.type == .indirect, let id = touch.identity as? NSObject else { return nil }
            return .init(id: id, device: touch.device as? NSObject,
                         phase: touch.phase, position: touch.normalizedPosition)
        }
        if dragRecognizer != nil {
            dragRecognizer?.touches(touches, at: now, send: send)
            scheduleRelease()
        }
        guard middleClickEnabled, recognizer.process(touches, at: gesture.timestamp),
              NSEvent.pressedMouseButtons == 0, InputAccess.canControlInput,
              let point = CGEvent(source: nil)?.location else { return true }
        MiddleClick.post(at: point)
        return true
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
