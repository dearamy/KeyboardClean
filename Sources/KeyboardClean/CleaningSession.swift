import Carbon
import CoreGraphics
import Foundation

struct LockTargets: Equatable, Hashable {
    var keyboard: Bool
    var pointer: Bool

    static let both = LockTargets(keyboard: true, pointer: true)
    static let keyboardOnly = LockTargets(keyboard: true, pointer: false)
    static let pointerOnly = LockTargets(keyboard: false, pointer: true)

    init(keyboard: Bool = true, pointer: Bool = true) {
        self.keyboard = keyboard
        self.pointer = pointer
    }

    init?(mask: Int) {
        guard (mask & ~3) == 0, mask != 0 else { return nil }
        self.keyboard = (mask & 1) != 0
        self.pointer = (mask & 2) != 0
    }

    var mask: Int {
        (keyboard ? 1 : 0) | (pointer ? 2 : 0)
    }

    var isEmpty: Bool { !keyboard && !pointer }
    var includesKeyboard: Bool { keyboard }
    var includesPointer: Bool { pointer }
    var includesTouchBar: Bool { keyboard }
    var allowsPointerUnlock: Bool { !pointer }

    // A global keyboard-cleaning shortcut must never reuse a pointer-only selection.
    var shortcutTargets: LockTargets { LockTargets(keyboard: true, pointer: pointer) }

    var duration: TimeInterval {
        pointer ? 60 : 10 * 60
    }

    var title: String {
        switch (keyboard, pointer) {
        case (true, true): return "Keyboard, Trackpad & Mouse"
        case (true, false): return "Keyboard"
        case (false, true): return "Trackpad & Mouse Only"
        case (false, false): return "None"
        }
    }

    var help: String {
        switch (keyboard, pointer) {
        case (true, true):
            return "Locks typing, trackpad, and connected mice. Auto-unlocks in 60 seconds."
        case (true, false):
            return "The trackpad and mouse stay active. Auto-unlocks in 10 minutes."
        case (false, true):
            return "Keyboard is NOT locked. Clean only the trackpad and mouse. Auto-unlocks in 60 seconds."
        case (false, false):
            return ""
        }
    }
}

enum ShortcutValidation: Equatable {
    case valid
    case needsCommand
    case needsTwoModifiers
    case disallowedModifier
    case unsupportedKey

    var message: String {
        switch self {
        case .valid:
            return ""
        case .needsCommand:
            return "Include Command (⌘) plus at least one other modifier."
        case .needsTwoModifiers:
            return "Use at least two modifiers plus a letter, number, or Space."
        case .disallowedModifier:
            return "Fn / Globe key cannot be used for cleaning shortcuts."
        case .unsupportedKey:
            return "Use a letter (A–Z), number (0–9), or Space as the main key."
        }
    }
}

struct CleaningShortcut: Equatable, Hashable {
    static let allowedModifierMask: CGEventFlags = [.maskControl, .maskAlternate, .maskShift, .maskCommand]
    static let modifierMask: CGEventFlags = [.maskControl, .maskAlternate, .maskShift, .maskCommand, .maskSecondaryFn]
    static let defaultLock = CleaningShortcut(
        key: CGKeyCode(kVK_ANSI_K),
        flags: [.maskControl, .maskAlternate, .maskCommand]
    )

    static let allowedKeyCodes: Set<CGKeyCode> = Set([
        kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F,
        kVK_ANSI_G, kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L,
        kVK_ANSI_M, kVK_ANSI_N, kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R,
        kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U, kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X,
        kVK_ANSI_Y, kVK_ANSI_Z,
        kVK_ANSI_0, kVK_ANSI_1, kVK_ANSI_2, kVK_ANSI_3, kVK_ANSI_4,
        kVK_ANSI_5, kVK_ANSI_6, kVK_ANSI_7, kVK_ANSI_8, kVK_ANSI_9,
        kVK_Space
    ].map(CGKeyCode.init))

    let key: CGKeyCode
    let flags: CGEventFlags

    func hash(into hasher: inout Hasher) {
        hasher.combine(key)
        hasher.combine(flags.rawValue)
    }

    init(key: CGKeyCode, flags: CGEventFlags) {
        self.key = key
        self.flags = flags.intersection(Self.allowedModifierMask)
    }

    init?(packed: Int) {
        let keyCode = CGKeyCode(packed & 0xFFFF)
        let modBits = (packed >> 16) & 0xFFFF
        var flags: CGEventFlags = []
        if (modBits & 1) != 0 { flags.insert(.maskControl) }
        if (modBits & 2) != 0 { flags.insert(.maskAlternate) }
        if (modBits & 4) != 0 { flags.insert(.maskShift) }
        if (modBits & 8) != 0 { flags.insert(.maskCommand) }
        let candidate = CleaningShortcut(key: keyCode, flags: flags)
        guard candidate.isValid else { return nil }
        self = candidate
    }

    var packed: Int {
        var modBits = 0
        if flags.contains(.maskControl) { modBits |= 1 }
        if flags.contains(.maskAlternate) { modBits |= 2 }
        if flags.contains(.maskShift) { modBits |= 4 }
        if flags.contains(.maskCommand) { modBits |= 8 }
        return (modBits << 16) | Int(key)
    }

    static func validate(key: CGKeyCode, flags: CGEventFlags) -> ShortcutValidation {
        guard allowedKeyCodes.contains(key) else { return .unsupportedKey }
        guard !flags.contains(.maskSecondaryFn) else { return .disallowedModifier }
        let normalized = flags.intersection(allowedModifierMask)
        guard normalized.contains(.maskCommand) else { return .needsCommand }
        let count = [CGEventFlags.maskControl, .maskAlternate, .maskShift, .maskCommand]
            .filter { normalized.contains($0) }.count
        guard count >= 2 else { return .needsTwoModifiers }
        return .valid
    }

    var isValid: Bool {
        Self.validate(key: key, flags: flags) == .valid
    }

    var carbonModifiers: UInt32 {
        var mods: UInt32 = 0
        if flags.contains(.maskControl) { mods |= UInt32(controlKey) }
        if flags.contains(.maskAlternate) { mods |= UInt32(optionKey) }
        if flags.contains(.maskShift) { mods |= UInt32(shiftKey) }
        if flags.contains(.maskCommand) { mods |= UInt32(cmdKey) }
        return mods
    }

    var label: String {
        var parts = ""
        if flags.contains(.maskControl) { parts += "⌃" }
        if flags.contains(.maskAlternate) { parts += "⌥" }
        if flags.contains(.maskShift) { parts += "⇧" }
        if flags.contains(.maskCommand) { parts += "⌘" }
        parts += Self.displayKeyName(for: key)
        return parts
    }

    var spokenLabel: String {
        var parts: [String] = []
        if flags.contains(.maskControl) { parts.append("Control") }
        if flags.contains(.maskAlternate) { parts.append("Option") }
        if flags.contains(.maskShift) { parts.append("Shift") }
        if flags.contains(.maskCommand) { parts.append("Command") }
        parts.append(Self.displayKeyName(for: key))
        return parts.joined(separator: ", ")
    }

    var isReleased: Bool {
        !CGEventSource.keyState(.hidSystemState, key: key)
            && CGEventSource.flagsState(.hidSystemState).intersection(flags).isEmpty
    }

    var canStartLock: Bool {
        isReleased && CGEventSource.flagsState(.hidSystemState).intersection(Self.modifierMask).isEmpty
    }

    static func modifierSymbols(for flags: CGEventFlags) -> String {
        let normalized = flags.intersection(allowedModifierMask)
        var out = ""
        if normalized.contains(.maskControl) { out += "⌃" }
        if normalized.contains(.maskAlternate) { out += "⌥" }
        if normalized.contains(.maskShift) { out += "⇧" }
        if normalized.contains(.maskCommand) { out += "⌘" }
        return out
    }

    static func displayKeyName(for key: CGKeyCode) -> String {
        if key == CGKeyCode(kVK_Space) { return "Space" }
        if let translated = translateKeyCode(key), !translated.isEmpty {
            return translated.uppercased()
        }
        return fallbackKeyNames[key] ?? "?"
    }

    private static func translateKeyCode(_ keyCode: CGKeyCode) -> String? {
        guard let source = TISCopyCurrentKeyboardLayoutInputSource()?.takeRetainedValue(),
              let rawPtr = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData) else {
            return nil
        }
        let cfData = Unmanaged<CFData>.fromOpaque(rawPtr).takeUnretainedValue()
        var deadKeyState: UInt32 = 0
        var chars = [UniChar](repeating: 0, count: 4)
        var length = 0
        let status: OSStatus = withExtendedLifetime(source) {
            guard CFDataGetLength(cfData) >= MemoryLayout<UCKeyboardLayout>.size,
                  let rawBytes = CFDataGetBytePtr(cfData) else {
                return OSStatus(paramErr)
            }
            return rawBytes.withMemoryRebound(to: UCKeyboardLayout.self, capacity: 1) { ptr in
                UCKeyTranslate(
                    ptr,
                    UInt16(keyCode),
                    UInt16(kUCKeyActionDisplay),
                    0,
                    UInt32(LMGetKbdType()),
                    OptionBits(kUCKeyTranslateNoDeadKeysMask),
                    &deadKeyState,
                    chars.count,
                    &length,
                    &chars
                )
            }
        }
        guard status == noErr, length > 0 else { return nil }
        let str = String(utf16CodeUnits: chars, count: length).trimmingCharacters(in: .whitespacesAndNewlines)
        return str.isEmpty ? nil : str
    }

    private static let fallbackKeyNames: [CGKeyCode: String] = [
        CGKeyCode(kVK_ANSI_A): "A", CGKeyCode(kVK_ANSI_B): "B", CGKeyCode(kVK_ANSI_C): "C",
        CGKeyCode(kVK_ANSI_D): "D", CGKeyCode(kVK_ANSI_E): "E", CGKeyCode(kVK_ANSI_F): "F",
        CGKeyCode(kVK_ANSI_G): "G", CGKeyCode(kVK_ANSI_H): "H", CGKeyCode(kVK_ANSI_I): "I",
        CGKeyCode(kVK_ANSI_J): "J", CGKeyCode(kVK_ANSI_K): "K", CGKeyCode(kVK_ANSI_L): "L",
        CGKeyCode(kVK_ANSI_M): "M", CGKeyCode(kVK_ANSI_N): "N", CGKeyCode(kVK_ANSI_O): "O",
        CGKeyCode(kVK_ANSI_P): "P", CGKeyCode(kVK_ANSI_Q): "Q", CGKeyCode(kVK_ANSI_R): "R",
        CGKeyCode(kVK_ANSI_S): "S", CGKeyCode(kVK_ANSI_T): "T", CGKeyCode(kVK_ANSI_U): "U",
        CGKeyCode(kVK_ANSI_V): "V", CGKeyCode(kVK_ANSI_W): "W", CGKeyCode(kVK_ANSI_X): "X",
        CGKeyCode(kVK_ANSI_Y): "Y", CGKeyCode(kVK_ANSI_Z): "Z",
        CGKeyCode(kVK_ANSI_0): "0", CGKeyCode(kVK_ANSI_1): "1", CGKeyCode(kVK_ANSI_2): "2",
        CGKeyCode(kVK_ANSI_3): "3", CGKeyCode(kVK_ANSI_4): "4", CGKeyCode(kVK_ANSI_5): "5",
        CGKeyCode(kVK_ANSI_6): "6", CGKeyCode(kVK_ANSI_7): "7", CGKeyCode(kVK_ANSI_8): "8",
        CGKeyCode(kVK_ANSI_9): "9",
        CGKeyCode(kVK_Space): "Space"
    ]
}

enum KeyboardInput {
    case down(CGKeyCode, flags: CGEventFlags, repeated: Bool)
    case up(CGKeyCode)
    case modifiers(CGEventFlags)
    case media
}

struct CleaningSession {
    enum EndReason: Equatable {
        case timeout
        case shortcut
    }

    static let holdDuration: TimeInterval = 2

    let targets: LockTargets
    let shortcut: CleaningShortcut
    let deadline: TimeInterval
    private var completed: EndReason?
    private var holdStartedAt: TimeInterval?
    private var pressedKeys: Set<CGKeyCode> = []
    private var suppressedKeys: Set<CGKeyCode> = []
    private var modifiers: CGEventFlags = []
    private var suppressedModifiers: CGEventFlags = []

    init(startedAt: TimeInterval, targets: LockTargets, shortcut: CleaningShortcut = .defaultLock) {
        self.targets = targets
        self.shortcut = shortcut.isValid ? shortcut : .defaultLock
        deadline = startedAt + targets.duration
    }

    /// Processes a keyboard event and returns `true` when the event should be suppressed.
    @discardableResult
    mutating func receive(_ input: KeyboardInput, at now: TimeInterval) -> Bool {
        // A key released after the threshold still counts if it beat the UI timer.
        completed = endReason(at: now)
        switch input {
        case let .down(key, flags, repeated):
            modifiers = flags.intersection(CleaningShortcut.modifierMask)
            let isFirstPress = pressedKeys.insert(key).inserted
            if key == shortcut.key, modifiers == shortcut.flags {
                if isFirstPress, !repeated, pressedKeys.count == 1 {
                    holdStartedAt = now
                }
            } else {
                holdStartedAt = nil
            }

            if targets.includesKeyboard {
                suppressedKeys.insert(key)
                suppressedModifiers = modifiers
                return true
            }

            // Pointer-only mode: pass through normal typing; swallow only the unlock primary key
            // once it starts a hold chord (and keep swallowing repeats until key-up).
            if key == shortcut.key {
                if isFirstPress, !repeated, holdStartedAt != nil {
                    suppressedKeys.insert(key)
                    return true
                }
                return suppressedKeys.contains(key)
            }
            return false

        case let .up(key):
            pressedKeys.remove(key)
            if key == shortcut.key {
                holdStartedAt = nil
            }
            if targets.includesKeyboard {
                suppressedKeys.remove(key)
                return true
            }
            return suppressedKeys.remove(key) != nil

        case let .modifiers(flags):
            modifiers = flags.intersection(CleaningShortcut.modifierMask)
            if modifiers != shortcut.flags {
                holdStartedAt = nil
            }
            if targets.includesKeyboard {
                suppressedModifiers = modifiers
                return true
            }
            return false

        case .media:
            holdStartedAt = nil
            return targets.includesKeyboard
        }
    }

    func remainingTime(at now: TimeInterval) -> TimeInterval {
        max(0, deadline - now)
    }

    func remainingFraction(at now: TimeInterval) -> Double {
        guard targets.duration > 0 else { return 0 }
        return min(1, max(0, remainingTime(at: now) / targets.duration))
    }

    func secondsRemaining(at now: TimeInterval) -> Int {
        Int(ceil(remainingTime(at: now)))
    }

    func holdProgress(at now: TimeInterval) -> Double {
        guard let holdStartedAt else { return 0 }
        return min(1, max(0, (now - holdStartedAt) / Self.holdDuration))
    }

    func endReason(at now: TimeInterval) -> EndReason? {
        if let completed { return completed }
        if now >= deadline { return .timeout }
        return holdProgress(at: now) == 1 ? .shortcut : nil
    }

    func releaseFilter(at now: TimeInterval) -> KeyboardReleaseFilter {
        KeyboardReleaseFilter(
            keys: suppressedKeys,
            modifiers: suppressedModifiers,
            deadline: now + KeyboardReleaseFilter.inactivityTimeout
        )
    }
}

/// Absorb the tail of a swallowed press while letting new keystrokes through.
struct KeyboardReleaseFilter {
    static let inactivityTimeout: TimeInterval = 1.5

    private var keys: Set<CGKeyCode>
    private var modifiers: CGEventFlags
    private var deadline: TimeInterval

    init(keys: Set<CGKeyCode>, modifiers: CGEventFlags, deadline: TimeInterval) {
        self.keys = keys
        self.modifiers = modifiers
        self.deadline = deadline
    }

    func isFinished(at now: TimeInterval) -> Bool {
        (keys.isEmpty && modifiers.isEmpty) || now >= deadline
    }

    mutating func suppresses(_ input: KeyboardInput, at now: TimeInterval) -> Bool {
        guard !isFinished(at: now) else { return false }
        switch input {
        case let .down(key, _, repeated):
            if repeated, keys.contains(key) {
                deadline = max(deadline, now + Self.inactivityTimeout)
                return true
            }
            if !repeated {
                keys.remove(key)
            }
            return false
        case let .up(key):
            return keys.remove(key) != nil
        case let .modifiers(flags):
            let released = modifiers.subtracting(flags)
            modifiers.formIntersection(flags)
            return !released.isEmpty
        case .media:
            return false
        }
    }
}
