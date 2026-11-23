import Carbon.HIToolbox

final class HotKeyManager {
    var onPress: (() -> Void)?
    private var hotKey: EventHotKeyRef?
    private var handler: EventHandlerRef?
    private static let identifier = EventHotKeyID(signature: 0x4B434C4E, id: 1) // KCLN

    @discardableResult
    func register() -> Bool {
        if hotKey != nil { return true }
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

        let status = RegisterEventHotKey(UInt32(CleaningShortcut.key),
                                         CleaningShortcut.carbonModifiers, Self.identifier,
                                         GetApplicationEventTarget(), OptionBits(kEventHotKeyExclusive), &hotKey)
        return status == noErr && hotKey != nil
    }

    func unregister() {
        if let hotKey { UnregisterEventHotKey(hotKey) }
        hotKey = nil
    }

    private func handle(_ event: EventRef) -> OSStatus {
        var identifier = EventHotKeyID()
        let status = GetEventParameter(event, EventParamName(kEventParamDirectObject),
                                       EventParamType(typeEventHotKeyID), nil,
                                       MemoryLayout<EventHotKeyID>.size, nil, &identifier)
        guard status == noErr, identifier.signature == Self.identifier.signature,
              identifier.id == Self.identifier.id, hotKey != nil else {
            return OSStatus(eventNotHandledErr)
        }
        onPress?()
        return noErr
    }

    deinit {
        unregister()
        if let handler { RemoveEventHandler(handler) }
    }
}
