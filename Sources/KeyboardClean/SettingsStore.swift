import Foundation

struct AppSettings: Equatable {
    var targets: LockTargets = .both
    var shortcut: CleaningShortcut = .defaultLock
    var threeFingerMiddleClick = false
}

final class SettingsStore {
    private static let versionKey = "settingsVersion"
    private static let targetsMaskKey = "lockTargetsMask"
    private static let shortcutPackedKey = "lockShortcutPacked"
    private static let middleClickKey = "threeFingerMiddleClick"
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
        return settings
    }

    func saveMiddleClick(_ enabled: Bool) {
        defaults.set(enabled, forKey: Self.middleClickKey)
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
