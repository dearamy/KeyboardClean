import AppKit
import CoreGraphics
import Foundation

final class KeyboardBlocker {
    var shouldSuppress: ((KeyboardInput) -> Bool)?

    private static let systemDefinedType = CGEventType(rawValue: 14)!
    private static let eventMask = [
        CGEventType.keyDown, .keyUp, .flagsChanged, systemDefinedType
    ].reduce(CGEventMask(0)) { $0 | (CGEventMask(1) << $1.rawValue) }

    private var port: CFMachPort?
    private var source: CFRunLoopSource?
    private var wasDisabled = false

    var isActive: Bool {
        guard let port, !wasDisabled, CFMachPortIsValid(port) else { return false }
        return CGEvent.tapIsEnabled(tap: port)
    }

    @discardableResult
    func start() -> Bool {
        stop()
        guard let port = CGEvent.tapCreate(
            tap: .cgSessionEventTap,
            place: .headInsertEventTap,
            options: .defaultTap,
            eventsOfInterest: Self.eventMask,
            callback: { _, type, event, context in
                guard let context else { return Unmanaged.passUnretained(event) }
                return Unmanaged<KeyboardBlocker>.fromOpaque(context)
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
        guard isActive else {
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
        case Self.systemDefinedType:
            // The auxiliary control subtype carries media, brightness, and volume keys.
            guard let systemEvent = NSEvent(cgEvent: event),
                  systemEvent.type == .systemDefined, systemEvent.subtype.rawValue == 8 else {
                return Unmanaged.passUnretained(event)
            }
            input = .media
        default:
            return Unmanaged.passUnretained(event)
        }
        return shouldSuppress?(input) == true ? nil : Unmanaged.passUnretained(event)
    }

    private func keyCode(for event: CGEvent) -> CGKeyCode {
        CGKeyCode(truncatingIfNeeded: event.getIntegerValueField(.keyboardEventKeycode))
    }

    deinit {
        stop()
    }
}
