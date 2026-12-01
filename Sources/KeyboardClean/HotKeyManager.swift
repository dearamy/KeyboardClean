import Carbon.HIToolbox

protocol HotKeyRegistering: AnyObject {
    var onPress: (() -> Void)? { get set }
    var onRecordedExistingPress: (() -> Void)? { get set }
    var isRecording: Bool { get set }
    func register(_ shortcut: CleaningShortcut) -> Bool
    func unregister()
}

final class HotKeyManager: HotKeyRegistering {
    var onPress: (() -> Void)?
    var onRecordedExistingPress: (() -> Void)?
    var isRecording = false

    private var hotKey: EventHotKeyRef?
    private var activeId: UInt32 = 1
    private var activeShortcut: CleaningShortcut?
    private var handler: EventHandlerRef?
    private static let signature: OSType = 0x4B434C4E // KCLN

    /// Atomically registers `shortcut`. If an existing hotkey is active and `shortcut` fails
    /// to register, the existing hotkey remains registered and functional.
    @discardableResult
    func register(_ shortcut: CleaningShortcut) -> Bool {
        guard shortcut.isValid else { return false }
        if hotKey != nil, activeShortcut == shortcut {
            return true
        }
        if handler == nil {
            var event = EventTypeSpec(eventClass: OSType(kEventClassKeyboard),
                                      eventKind: UInt32(kEventHotKeyPressed))
            let status = InstallEventHandler(GetApplicationEventTarget(), { _, event, context in
                guard let event, let context else { return OSStatus(eventNotHandledErr) }
                let manager = Unmanaged<HotKeyManager>.fromOpaque(context).takeUnretainedValue()
                return manager.handle(event)
            }, 1, &event, Unmanaged.passUnretained(self).toOpaque(), &handler)
            guard status == noErr else { return false }
        }

        let probeId: UInt32 = (activeId == 1) ? 2 : 1
        var probeRef: EventHotKeyRef?
        let identifier = EventHotKeyID(signature: Self.signature, id: probeId)
        let status = RegisterEventHotKey(UInt32(shortcut.key),
                                         shortcut.carbonModifiers, identifier,
                                         GetApplicationEventTarget(), OptionBits(kEventHotKeyExclusive), &probeRef)
        guard status == noErr, let probeRef else {
            return false
        }

        if let previous = hotKey {
            UnregisterEventHotKey(previous)
        }
        hotKey = probeRef
        activeId = probeId
        activeShortcut = shortcut
        return true
    }

    func unregister() {
        if let hotKey { UnregisterEventHotKey(hotKey) }
        hotKey = nil
        activeShortcut = nil
    }

    private func handle(_ event: EventRef) -> OSStatus {
        var identifier = EventHotKeyID()
        let status = GetEventParameter(event, EventParamName(kEventParamDirectObject),
                                       EventParamType(typeEventHotKeyID), nil,
                                       MemoryLayout<EventHotKeyID>.size, nil, &identifier)
        guard status == noErr, identifier.signature == Self.signature,
              identifier.id == activeId, hotKey != nil else {
            return OSStatus(eventNotHandledErr)
        }
        if isRecording {
            onRecordedExistingPress?()
        } else {
            onPress?()
        }
        return noErr
    }

    deinit {
        unregister()
        if let handler { RemoveEventHandler(handler) }
    }
}
