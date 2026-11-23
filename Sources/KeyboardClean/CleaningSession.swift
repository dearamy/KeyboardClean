import Carbon.HIToolbox
import CoreGraphics
import Foundation

enum CleaningShortcut {
    static let key = CGKeyCode(kVK_ANSI_K)
    static let flags: CGEventFlags = [.maskControl, .maskAlternate, .maskCommand]
    static let modifierMask: CGEventFlags = [flags, .maskShift, .maskSecondaryFn]
    static let carbonModifiers = UInt32(controlKey | optionKey | cmdKey)
    static let label = "⌃⌥⌘K"
    static let spokenLabel = "Control, Option, Command, K"

    static var isReleased: Bool {
        !CGEventSource.keyState(.hidSystemState, key: key)
            && CGEventSource.flagsState(.hidSystemState).intersection(flags).isEmpty
    }

    static var canStartLock: Bool {
        isReleased && CGEventSource.flagsState(.hidSystemState).intersection(modifierMask).isEmpty
    }
}

enum KeyboardInput {
    case down(CGKeyCode, flags: CGEventFlags, repeated: Bool)
    case up(CGKeyCode)
    case modifiers(CGEventFlags)
    case media
}

enum CleaningMode: CaseIterable, Hashable {
    case keyboardOnly
    case keyboardAndPointer

    var title: String {
        switch self {
        case .keyboardOnly: return "Keyboard Only"
        case .keyboardAndPointer: return "Keyboard, Trackpad & Mouse"
        }
    }

    var help: String {
        switch self {
        case .keyboardOnly: return "The trackpad and mouse stay active. Auto-unlocks in 10 minutes."
        case .keyboardAndPointer: return "Also locks any connected mouse. Auto-unlocks in 60 seconds."
        }
    }

    var duration: TimeInterval {
        self == .keyboardAndPointer ? 60 : 10 * 60
    }

    var includesPointer: Bool { self == .keyboardAndPointer }
}

struct CleaningSession {
    enum EndReason: Equatable {
        case timeout
        case shortcut
    }

    static let holdDuration: TimeInterval = 2

    let mode: CleaningMode
    private let deadline: TimeInterval
    private var completed: EndReason?
    private var holdStartedAt: TimeInterval?
    private var suppressedKeys: Set<CGKeyCode> = []
    private var modifiers: CGEventFlags = []

    init(startedAt: TimeInterval, mode: CleaningMode) {
        self.mode = mode
        deadline = startedAt + mode.duration
    }

    mutating func receive(_ input: KeyboardInput, at now: TimeInterval) {
        // A key released after the threshold still counts if it beat the UI timer.
        completed = endReason(at: now)
        switch input {
        case let .down(key, flags, repeated):
            modifiers = flags.intersection(CleaningShortcut.modifierMask)
            let isFirstPress = suppressedKeys.insert(key).inserted
            guard key == CleaningShortcut.key, modifiers == CleaningShortcut.flags else {
                holdStartedAt = nil
                return
            }
            if isFirstPress, !repeated, suppressedKeys.count == 1 {
                holdStartedAt = now
            }
        case let .up(key):
            suppressedKeys.remove(key)
            if key == CleaningShortcut.key {
                holdStartedAt = nil
            }
        case let .modifiers(flags):
            modifiers = flags.intersection(CleaningShortcut.modifierMask)
            if modifiers != CleaningShortcut.flags {
                holdStartedAt = nil
            }
        case .media:
            break
        }
    }

    func secondsRemaining(at now: TimeInterval) -> Int {
        Int(ceil(max(0, deadline - now)))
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

    func releaseFilter(at now: TimeInterval, endingByShortcut: Bool = false) -> KeyboardReleaseFilter {
        KeyboardReleaseFilter(keys: suppressedKeys, modifiers: modifiers, deadline: now + 1,
                              endingByShortcut: endingByShortcut)
    }
}

/// Absorb the tail of a swallowed press while letting new keystrokes through.
struct KeyboardReleaseFilter {
    private var keys: Set<CGKeyCode>
    private var modifiers: CGEventFlags
    private let deadline: TimeInterval
    private let endingByShortcut: Bool

    init(keys: Set<CGKeyCode>, modifiers: CGEventFlags, deadline: TimeInterval, endingByShortcut: Bool) {
        self.keys = keys
        self.modifiers = modifiers
        self.deadline = deadline
        self.endingByShortcut = endingByShortcut
    }

    func isFinished(at now: TimeInterval, shortcutReleased: @autoclosure () -> Bool = true) -> Bool {
        if keys.isEmpty && modifiers.isEmpty { return true }
        return now >= deadline && (!endingByShortcut || shortcutReleased())
    }

    mutating func suppresses(_ input: KeyboardInput, at now: TimeInterval,
                             shortcutReleased: @autoclosure () -> Bool = true) -> Bool {
        guard !isFinished(at: now, shortcutReleased: shortcutReleased()) else { return false }
        switch input {
        case let .down(key, _, repeated):
            if repeated { return keys.contains(key) }
            keys.remove(key)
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
