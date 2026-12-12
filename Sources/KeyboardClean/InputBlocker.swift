import AppKit
import CoreGraphics
import Foundation

protocol InputBlocking: AnyObject {
    var shouldSuppress: ((KeyboardInput) -> Bool)? { get set }
    var onDisabled: (() -> Void)? { get set }
    var suppressPointer: Bool { get set }
    var isActive: Bool { get }
    func start(targets: LockTargets, beforeAttempt: () -> Bool) -> Bool
    func startRecording() -> Bool
    func stop()
}

final class InputBlocker: InputBlocking {
    var shouldSuppress: ((KeyboardInput) -> Bool)?
    var onDisabled: (() -> Void)?

    static let systemDefinedType = UInt32(NSEvent.EventType.systemDefined.rawValue)
    static let auxiliaryMouseSubtype: Int16 = 7
    static let mediaKeySubtype: Int16 = 8
    static let ejectKeySubtype: Int16 = 10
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
    // These AppKit kinds can be stripped from a HID tap even with input-control access.
    // Request them where available; they must not invalidate an otherwise complete HID lock.
    private static let appKitOnlyGestureMask = mask(for: [NSEvent.EventType.rotate, .smartMagnify, .pressure, .directTouch]
        .map { UInt32($0.rawValue) })
    private static let corePointerMask = mask(for: pointerTypes.map(\.rawValue))
    private static let pointerMask = corePointerMask | mask(for: gestureTypes.map { UInt32($0.rawValue) })

    private static let recordingMask = mask(for: keyboardTypes.map(\.rawValue))

    static func eventMask(for targets: LockTargets) -> CGEventMask {
        // Keyboard events are needed even in pointer-only mode for hold-to-unlock.
        let keyboardAndSystem = recordingMask | mask(for: [systemDefinedType])
        return targets.includesPointer ? keyboardAndSystem | pointerMask : keyboardAndSystem
    }

    static func requiredMask(for targets: LockTargets) -> CGEventMask {
        eventMask(for: targets) & ~appKitOnlyGestureMask
    }

    static func isPointerEvent(rawType: UInt32, subtype: Int16? = nil) -> Bool {
        if rawType == systemDefinedType { return subtype == auxiliaryMouseSubtype }
        return rawType < CGEventMask.bitWidth && pointerMask & (CGEventMask(1) << rawType) != 0
    }

    static let primaryMouseButtons: [CGMouseButton] = [.left, .right, .center]
    static let extraMouseButtonMask: UInt = ~primaryMouseButtons.reduce(UInt(0)) {
        $0 | (UInt(1) << UInt($1.rawValue))
    }

    static var pointerButtonsAreReleased: Bool {
        pointerButtonsAreReleased(for: .pointerOnly)
    }

    static func pointerButtonsAreReleased(
        for targets: LockTargets,
        isPrimaryButtonPressed: (CGMouseButton) -> Bool = {
            CGEventSource.buttonState(.hidSystemState, button: $0)
        },
        pressedMouseButtonsMask: () -> UInt = {
            UInt(bitPattern: NSEvent.pressedMouseButtons)
        }
    ) -> Bool {
        guard targets.includesPointer else { return true }
        guard primaryMouseButtons.allSatisfy({ !isPrimaryButtonPressed($0) }) else { return false }
        return (pressedMouseButtonsMask() & extraMouseButtonMask) == 0
    }

    private var port: CFMachPort?
    private var source: CFRunLoopSource?
    private var wasDisabled = false
    private var generation: UInt64 = 0
    var suppressPointer = false

    var isActive: Bool {
        guard let port, !wasDisabled, CFMachPortIsValid(port) else { return false }
        return CGEvent.tapIsEnabled(tap: port)
    }

    static func canInstallTap(for targets: LockTargets) -> Bool {
        let probe = InputBlocker()
        return probe.start(targets: targets)
    }

    @discardableResult
    func start(targets: LockTargets, beforeAttempt: () -> Bool = { true }) -> Bool {
        stop()
        let installed = Self.installCleaningTap(for: targets, beforeAttempt: beforeAttempt) { events, location in
            self.install(events: events, required: Self.requiredMask(for: targets), at: location)
        }
        guard installed, beforeAttempt() else {
            stop()
            return false
        }
        return true
    }

    static func installCleaningTap(
        for targets: LockTargets,
        beforeAttempt: () -> Bool,
        install: (CGEventMask, CGEventTapLocation) -> Bool
    ) -> Bool {
        // A later session tap can miss system shortcuts. Refuse a partial lock instead of downgrading.
        guard beforeAttempt() else { return false }
        return install(eventMask(for: targets), .cghidEventTap)
    }

    @discardableResult
    func startRecording() -> Bool {
        stop()
        let mask = Self.recordingMask
        for location: CGEventTapLocation in [.cghidEventTap, .cgSessionEventTap] {
            if install(events: mask, required: mask, at: location) { return true }
        }
        return false
    }

    private func install(events: CGEventMask, required: CGEventMask, at location: CGEventTapLocation) -> Bool {
        guard let port = CGEvent.tapCreate(
            tap: location,
            place: .headInsertEventTap,
            options: .defaultTap,
            eventsOfInterest: events,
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
        guard isActive, Self.installedTapContains(required, at: location) else {
            stop()
            return false
        }
        return true
    }

    func stop() {
        generation &+= 1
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

    func handle(type: CGEventType, event: CGEvent) -> Unmanaged<CGEvent>? {
        let input: KeyboardInput
        switch type {
        case .tapDisabledByTimeout, .tapDisabledByUserInput:
            guard !wasDisabled else { return Unmanaged.passUnretained(event) }
            wasDisabled = true
            let disabledGeneration = generation
            // Leave the tap callback promptly; never restart an interrupted lock silently.
            DispatchQueue.main.async { [weak self] in
                guard let self, self.generation == disabledGeneration, self.wasDisabled else { return }
                self.onDisabled?()
            }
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
            guard [Self.mediaKeySubtype, Self.ejectKeySubtype].contains(systemEvent.subtype.rawValue) else {
                return Unmanaged.passUnretained(event)
            }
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

    static func installedTapContains(_ required: CGEventMask, at location: CGEventTapLocation,
                                     options: CGEventTapOptions = .defaultTap) -> Bool {
        var count: UInt32 = 0
        guard CGGetEventTapList(0, nil, &count) == .success, count > 0 else { return false }
        var taps = Array(repeating: CGEventTapInformation(), count: Int(count))
        guard CGGetEventTapList(count, &taps, &count) == .success else { return false }
        return taps.prefix(Int(count)).contains {
            hasRequiredCoverage($0, events: required, at: location, options: options)
        }
    }

    static func hasRequiredCoverage(_ tap: CGEventTapInformation, events: CGEventMask,
                                    at location: CGEventTapLocation, options: CGEventTapOptions = .defaultTap) -> Bool {
        tap.tappingProcess == getpid() && tap.tapPoint == location &&
            tap.options == options && tap.enabled && (tap.eventsOfInterest & events) == events
    }

    deinit {
        stop()
    }
}
