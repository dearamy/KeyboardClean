import Foundation

struct AppSettings: Equatable {
    var targets: LockTargets = .both
    var shortcut: CleaningShortcut = .defaultLock
    var threeFingerMiddleClick = false
    var tapDragEnabled = false
    var tapDragWindow = TapDragWindow.standard
}

struct TapDragWindow: Equatable {
    static let range = 100...300
    static let standard = TapDragWindow(milliseconds: 150)
    let milliseconds: Int

    init(milliseconds: Int) {
        self.milliseconds = min(Self.range.upperBound, max(Self.range.lowerBound, milliseconds))
    }

    var seconds: TimeInterval { Double(milliseconds) / 1000 }
}

final class SettingsStore {
    private static let versionKey = "settingsVersion"
    private static let targetsMaskKey = "lockTargetsMask"
    private static let shortcutPackedKey = "lockShortcutPacked"
    private static let middleClickKey = "threeFingerMiddleClick"
    private static let tapDragKey = "tapDragEnabled"
    private static let tapDragWindowKey = "tapDragWindowMS"
    private static let legacyPointerKey = "lockTrackpadAndMouse"
    private static let currentVersion = 2

    private let defaults: UserDefaults

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    func load() -> AppSettings {
        var settings = AppSettings()

        if let rawMask = defaults.object(forKey: Self.targetsMaskKey) as? Int,
           let parsed = LockTargets(mask: rawMask) {
            settings.targets = parsed
        } else if defaults.object(forKey: Self.targetsMaskKey) == nil,
                  let legacyPointer = defaults.object(forKey: Self.legacyPointerKey) as? Bool {
            settings.targets = legacyPointer ? .both : .keyboardOnly
        }

        if let rawShortcut = defaults.object(forKey: Self.shortcutPackedKey) as? Int,
           let parsed = CleaningShortcut(packed: rawShortcut) {
            settings.shortcut = parsed
        }

        settings.threeFingerMiddleClick = defaults.bool(forKey: Self.middleClickKey)
        settings.tapDragEnabled = defaults.bool(forKey: Self.tapDragKey)
        if let ms = defaults.object(forKey: Self.tapDragWindowKey) as? Int {
            settings.tapDragWindow = TapDragWindow(milliseconds: ms)
        }
        return settings
    }

    func saveMiddleClick(_ enabled: Bool) {
        defaults.set(enabled, forKey: Self.middleClickKey)
    }

    func saveTapDrag(enabled: Bool, window: TapDragWindow) {
        defaults.set(enabled, forKey: Self.tapDragKey)
        defaults.set(window.milliseconds, forKey: Self.tapDragWindowKey)
    }

    @discardableResult
    func saveTargets(_ targets: LockTargets) -> Bool {
        guard !targets.isEmpty else { return false }
        defaults.set(Self.currentVersion, forKey: Self.versionKey)
        defaults.set(targets.mask, forKey: Self.targetsMaskKey)
        return true
    }

    @discardableResult
    func saveShortcut(_ shortcut: CleaningShortcut) -> Bool {
        guard shortcut.isValid else { return false }
        defaults.set(Self.currentVersion, forKey: Self.versionKey)
        defaults.set(shortcut.packed, forKey: Self.shortcutPackedKey)
        return true
    }
}
