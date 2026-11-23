import AppKit
import CoreGraphics
import Foundation

final class InputBlocker {
    var shouldSuppress: ((KeyboardInput) -> Bool)?

    static let systemDefinedType = UInt32(NSEvent.EventType.systemDefined.rawValue)
    static let auxiliaryMouseSubtype: Int16 = 7
    static let mediaKeySubtype: Int16 = 8
    private static let keyboardTypes: [CGEventType] = [.keyDown, .keyUp, .flagsChanged]
    private static let pointerTypes: [CGEventType] = [
        .leftMouseDown, .leftMouseUp, .rightMouseDown, .rightMouseUp,
        .otherMouseDown, .otherMouseUp, .mouseMoved,
        .leftMouseDragged, .rightMouseDragged, .otherMouseDragged, .scrollWheel
    ]
    private static let gestureTypes: [NSEvent.EventType] = [
        .rotate, .beginGesture, .endGesture, .gesture, .magnify, .swipe, .smartMagnify,
        .pressure, .directTouch
    ]
    private static let corePointerMask = mask(for: pointerTypes.map(\.rawValue))
    private static let pointerMask = corePointerMask | mask(for: gestureTypes.map { UInt32($0.rawValue) })

    static func requiredMask(for mode: CleaningMode) -> CGEventMask {
        let keyboard = mask(for: keyboardTypes.map(\.rawValue))
        return mode.includesPointer ? keyboard | corePointerMask : keyboard
    }

    static func eventMask(for mode: CleaningMode) -> CGEventMask {
        let mediaAndKeyboard = requiredMask(for: .keyboardOnly) | mask(for: [systemDefinedType])
        return mode.includesPointer ? mediaAndKeyboard | pointerMask : mediaAndKeyboard
    }

    static func isPointerEvent(rawType: UInt32, subtype: Int16? = nil) -> Bool {
        if rawType == systemDefinedType { return subtype == auxiliaryMouseSubtype }
        return rawType < CGEventMask.bitWidth && pointerMask & (CGEventMask(1) << rawType) != 0
    }

    static var pointerButtonsAreReleased: Bool {
        [CGMouseButton.left, .right, .center].allSatisfy {
            !CGEventSource.buttonState(.hidSystemState, button: $0)
        }
    }

    private var port: CFMachPort?
    private var source: CFRunLoopSource?
    private var wasDisabled = false
    var suppressPointer = false

    var isActive: Bool {
        guard let port, !wasDisabled, CFMachPortIsValid(port) else { return false }
        return CGEvent.tapIsEnabled(tap: port)
    }

    static func canInstallTap(for mode: CleaningMode) -> Bool {
        let probe = InputBlocker()
        // No callback filters keys and pointer filtering stays off for this probe.
        return probe.start(mode: mode)
    }

    @discardableResult
    func start(mode: CleaningMode) -> Bool {
        stop()
        // Input methods can install HID taps, before anything reaches a session tap.
        for location: CGEventTapLocation in [.cghidEventTap, .cgSessionEventTap] {
            if install(mode: mode, at: location) { return true }
        }
        return false
    }

    private func install(mode: CleaningMode, at location: CGEventTapLocation) -> Bool {
        guard let port = CGEvent.tapCreate(
            tap: location,
            place: .headInsertEventTap,
            options: .defaultTap,
            eventsOfInterest: Self.eventMask(for: mode),
            callback: { _, type, event, context in
                guard let context else { return Unmanaged.passUnretained(event) }
                return Unmanaged<InputBlocker>.fromOpaque(context)
                    .takeUnretainedValue().handle(type: type, event: event)
            },
            userInfo: Unmanaged.passUnretained(self).toOpaque()
        ) else { return false }

        guard let source = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, port, 0) else {
            CFMachPortInvalidate(port)
            return false
        }
        self.port = port
        self.source = source
        CFRunLoopAddSource(CFRunLoopGetMain(), source, .commonModes)
        CGEvent.tapEnable(tap: port, enable: true)
        guard isActive, Self.installedTapContains(Self.requiredMask(for: mode), at: location) else {
            stop()
            return false
        }
        return true
    }

    func stop() {
        if let source { CFRunLoopRemoveSource(CFRunLoopGetMain(), source, .commonModes) }
        if let port {
            CGEvent.tapEnable(tap: port, enable: false)
            CFMachPortInvalidate(port)
        }
        source = nil
        port = nil
        wasDisabled = false
        suppressPointer = false
    }

    private func handle(type: CGEventType, event: CGEvent) -> Unmanaged<CGEvent>? {
        let input: KeyboardInput
        switch type {
        case .tapDisabledByTimeout, .tapDisabledByUserInput:
            wasDisabled = true
            return Unmanaged.passUnretained(event)
        case .keyDown:
            input = .down(keyCode(for: event), flags: event.flags,
                          repeated: event.getIntegerValueField(.keyboardEventAutorepeat) != 0)
        case .keyUp:
            input = .up(keyCode(for: event))
        case .flagsChanged:
            input = .modifiers(event.flags)
        case _ where type.rawValue == Self.systemDefinedType:
            guard let systemEvent = NSEvent(cgEvent: event),
                  systemEvent.type == .systemDefined else {
                return Unmanaged.passUnretained(event)
            }
            if Self.isPointerEvent(rawType: type.rawValue, subtype: systemEvent.subtype.rawValue) {
                return suppressPointer ? nil : Unmanaged.passUnretained(event)
            }
            guard systemEvent.subtype.rawValue == Self.mediaKeySubtype else { return Unmanaged.passUnretained(event) }
            input = .media
        default:
            if suppressPointer && Self.isPointerEvent(rawType: type.rawValue) { return nil }
            return Unmanaged.passUnretained(event)
        }
        return shouldSuppress?(input) == true ? nil : Unmanaged.passUnretained(event)
    }

    private func keyCode(for event: CGEvent) -> CGKeyCode {
        CGKeyCode(truncatingIfNeeded: event.getIntegerValueField(.keyboardEventKeycode))
    }

    private static func mask(for types: [UInt32]) -> CGEventMask {
        types.reduce(0) { $0 | (CGEventMask(1) << $1) }
    }

    private static func installedTapContains(_ required: CGEventMask, at location: CGEventTapLocation) -> Bool {
        // macOS can grant only a subset of the requested event mask.
        var count: UInt32 = 0
        guard CGGetEventTapList(0, nil, &count) == .success, count > 0 else { return false }
        var taps = Array(repeating: CGEventTapInformation(), count: Int(count))
        guard CGGetEventTapList(count, &taps, &count) == .success else { return false }
        return taps.prefix(Int(count)).contains {
            $0.tappingProcess == getpid() && $0.tapPoint == location &&
                $0.options == .defaultTap && $0.enabled && ($0.eventsOfInterest & required) == required
        }
    }

    deinit {
        stop()
    }
}
