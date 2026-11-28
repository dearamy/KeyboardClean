import Foundation

public enum AppLanguage: String, CaseIterable, Identifiable, Equatable, Sendable {
    case system
    case english = "en"
    case simplifiedChinese = "zh-Hans"

    public var id: String { rawValue }

    public func resolvedIsChinese(preferredLanguages: [String] = Locale.preferredLanguages) -> Bool {
        switch self {
        case .english:
            return false
        case .simplifiedChinese:
            return true
        case .system:
            guard let first = preferredLanguages.first?.lowercased() else { return false }
            return first.hasPrefix("zh")
        }
    }
}

public enum InspectionSurface: String, CaseIterable, Identifiable, Equatable, Sendable {
    case pureBlack
    case pureWhite
    case neutralGray
    case alignmentGrid
    case pixelRed
    case pixelGreen
    case pixelBlue

    public var id: String { rawValue }

    /// Primary surfaces featured directly on the home screen.
    public static let primarySurfaces: [InspectionSurface] = [
        .pureBlack, .pureWhite, .neutralGray, .alignmentGrid
    ]

    /// RGB dead/stuck pixel inspection surfaces available in the live cleaning HUD.
    public static let pixelCheckSurfaces: [InspectionSurface] = [
        .pixelRed, .pixelGreen, .pixelBlue
    ]

    public var usesLightForeground: Bool {
        switch self {
        case .pureBlack, .alignmentGrid, .pixelRed, .pixelBlue:
            return true
        case .pureWhite, .neutralGray, .pixelGreen:
            return false
        }
    }

    public func title(isChinese: Bool) -> String {
        switch self {
        case .pureBlack: return isChinese ? "纯黑查灰" : "Pure Black"
        case .pureWhite: return isChinese ? "纯白查污" : "Pure White"
        case .neutralGray: return isChinese ? "中性灰" : "Neutral Gray"
        case .alignmentGrid: return isChinese ? "分区网格" : "Wipe Grid"
        case .pixelRed: return isChinese ? "红屏测点" : "Red Check"
        case .pixelGreen: return isChinese ? "绿屏测点" : "Green Check"
        case .pixelBlue: return isChinese ? "蓝屏测点" : "Blue Check"
        }
    }

    public func summary(isChinese: Bool) -> String {
        switch self {
        case .pureBlack:
            return isChinese ? "突出灰尘、绒毛与指纹反光" : "Highlights dust, lint, and fingerprints"
        case .pureWhite:
            return isChinese ? "方便发现暗点、油渍与污痕" : "Reveals smudges, dark specks, and uneven sheen"
        case .neutralGray:
            return isChinese ? "均衡检查擦痕与屏幕均匀度" : "Balanced gray for checking streaks and uniformity"
        case .alignmentGrid:
            return isChinese ? "分区引导擦拭，不留边角死角" : "Subtle section grid for methodical screen wiping"
        case .pixelRed:
            return isChinese ? "检查红色子像素与亮点" : "Inspect red subpixels and stuck pixels"
        case .pixelGreen:
            return isChinese ? "检查绿色子像素与亮点" : "Inspect green subpixels and stuck pixels"
        case .pixelBlue:
            return isChinese ? "检查蓝色子像素与亮点" : "Inspect blue subpixels and stuck pixels"
        }
    }
}

public enum CleaningDurationPreset: Int, CaseIterable, Identifiable, Equatable, Sendable {
    case seconds30 = 30
    case minute1 = 60
    case minutes2 = 120
    case minutes5 = 300
    case manual = 0

    public var id: Int { rawValue }

    public var durationSeconds: TimeInterval? {
        rawValue > 0 ? TimeInterval(rawValue) : nil
    }

    public func shortLabel(isChinese: Bool) -> String {
        switch self {
        case .seconds30: return isChinese ? "30 秒" : "30s"
        case .minute1: return isChinese ? "1 分钟" : "1m"
        case .minutes2: return isChinese ? "2 分钟" : "2m"
        case .minutes5: return isChinese ? "5 分钟" : "5m"
        case .manual: return isChinese ? "手动" : "Manual"
        }
    }

    public func badgeLabel(isChinese: Bool) -> String {
        switch self {
        case .seconds30: return isChinese ? "倒计时 0:30" : "Timer 0:30"
        case .minute1: return isChinese ? "倒计时 1:00" : "Timer 1:00"
        case .minutes2: return isChinese ? "倒计时 2:00" : "Timer 2:00"
        case .minutes5: return isChinese ? "倒计时 5:00" : "Timer 5:00"
        case .manual: return isChinese ? "手动结束" : "Manual exit"
        }
    }
}

public struct DisplayDescriptor: Equatable, Hashable, Identifiable, Sendable {
    public let id: UInt32
    public let name: String
    public let width: Int
    public let height: Int
    public let isMain: Bool

    public init(id: UInt32, name: String, width: Int, height: Int, isMain: Bool) {
        self.id = id
        self.name = name
        self.width = width
        self.height = height
        self.isMain = isMain
    }

    public var resolutionText: String {
        "\(width) × \(height)"
    }
}

public enum DisplayTarget: Equatable, Hashable, Sendable {
    case allDisplays
    case single(displayID: UInt32)

    public func resolvedDisplayIDs(from displays: [DisplayDescriptor]) -> [UInt32] {
        switch self {
        case .allDisplays:
            return displays.map(\.id)
        case .single(let id):
            if displays.contains(where: { $0.id == id }) {
                return [id]
            }
            if let main = displays.first(where: \.isMain) ?? displays.first {
                return [main.id]
            }
            return []
        }
    }
}

/// Action decided for a foreground local keyboard event inside the sandboxed Screen Care app.
public enum LocalKeyAction: Equatable, Sendable {
    case exitCleaning
    case passThrough
    case absorb
}

public enum ForegroundKeyGuard {
    public static let escapeKeyCode: UInt16 = 53

    /// Evaluates a foreground `keyDown` event directed at the Screen Care app.
    /// Escape and Cmd+. always exit immediately; system/app Command shortcuts pass through
    /// so users can always switch apps or quit normally; ordinary typing is quietly absorbed
    /// when `guardEnabled` is true so wiping the keyboard causes no beeps or stray edits.
    public static func evaluate(
        keyCode: UInt16,
        hasCommand: Bool,
        hasControl: Bool,
        hasOption: Bool,
        charactersIgnoringModifiers: String?,
        guardEnabled: Bool
    ) -> LocalKeyAction {
        if keyCode == escapeKeyCode {
            return .exitCleaning
        }
        if hasCommand && !hasControl && !hasOption,
           charactersIgnoringModifiers?.lowercased() == "." {
            return .exitCleaning
        }
        if hasCommand {
            return .passThrough
        }
        return guardEnabled ? .absorb : .passThrough
    }
}

/// Pure, timestamp-driven session state for Screen Care cleaning and inspection sessions.
public struct ScreenCareSession: Equatable, Sendable {
    public var surface: InspectionSurface
    public let durationPreset: CleaningDurationPreset
    public let startedAt: TimeInterval
    public let deadline: TimeInterval?
    public private(set) var absorbedKeyCount: Int
    public var controlsVisible: Bool

    public init(
        surface: InspectionSurface,
        durationPreset: CleaningDurationPreset,
        startedAt: TimeInterval
    ) {
        self.surface = surface
        self.durationPreset = durationPreset
        self.startedAt = startedAt
        self.deadline = durationPreset.durationSeconds.map { startedAt + $0 }
        self.absorbedKeyCount = 0
        self.controlsVisible = true
    }

    public func remainingTime(at now: TimeInterval) -> TimeInterval? {
        guard let deadline else { return nil }
        return max(0, deadline - now)
    }

    public func remainingSeconds(at now: TimeInterval) -> Int? {
        guard let remaining = remainingTime(at: now) else { return nil }
        return max(0, Int(ceil(remaining)))
    }

    public func remainingFraction(at now: TimeInterval) -> Double? {
        guard let total = durationPreset.durationSeconds, total > 0,
              let remaining = remainingTime(at: now) else {
            return nil
        }
        return min(1.0, max(0.0, remaining / total))
    }

    public func elapsedSeconds(at now: TimeInterval) -> Int {
        max(0, Int(floor(max(0, now - startedAt))))
    }

    public func isExpired(at now: TimeInterval) -> Bool {
        guard let deadline else { return false }
        return now >= deadline
    }

    public mutating func recordAbsorbedKey() {
        absorbedKeyCount += 1
    }

    public static func formatClock(seconds: Int) -> String {
        let clamped = max(0, seconds)
        return String(format: "%d:%02d", clamped / 60, clamped % 60)
    }
}

public struct ScreenCareSettings: Equatable, Sendable {
    public var defaultSurface: InspectionSurface
    public var defaultDuration: CleaningDurationPreset
    public var foregroundKeyGuardEnabled: Bool
    public var endOnAppSwitch: Bool
    public var language: AppLanguage
    public var completedSessionsCount: Int
    public var lastCleanedTimestamp: TimeInterval?

    public init(
        defaultSurface: InspectionSurface = .pureBlack,
        defaultDuration: CleaningDurationPreset = .minute1,
        foregroundKeyGuardEnabled: Bool = true,
        endOnAppSwitch: Bool = true,
        language: AppLanguage = .system,
        completedSessionsCount: Int = 0,
        lastCleanedTimestamp: TimeInterval? = nil
    ) {
        self.defaultSurface = defaultSurface
        self.defaultDuration = defaultDuration
        self.foregroundKeyGuardEnabled = foregroundKeyGuardEnabled
        self.endOnAppSwitch = endOnAppSwitch
        self.language = language
        self.completedSessionsCount = completedSessionsCount
        self.lastCleanedTimestamp = lastCleanedTimestamp
    }
}

public final class ScreenCareSettingsStore {
    private static let surfaceKey = "screenCare.defaultSurface"
    private static let durationKey = "screenCare.defaultDuration"
    private static let keyGuardKey = "screenCare.foregroundKeyGuardEnabled"
    private static let endOnSwitchKey = "screenCare.endOnAppSwitch"
    private static let languageKey = "screenCare.language"
    private static let completedCountKey = "screenCare.completedSessionsCount"
    private static let lastCleanedKey = "screenCare.lastCleanedTimestamp"

    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
    }

    public func load() -> ScreenCareSettings {
        var settings = ScreenCareSettings()

        if let rawSurface = defaults.string(forKey: Self.surfaceKey),
           let surface = InspectionSurface(rawValue: rawSurface) {
            settings.defaultSurface = surface
        }
        if defaults.object(forKey: Self.durationKey) != nil,
           let duration = CleaningDurationPreset(rawValue: defaults.integer(forKey: Self.durationKey)) {
            settings.defaultDuration = duration
        }
        if defaults.object(forKey: Self.keyGuardKey) != nil {
            settings.foregroundKeyGuardEnabled = defaults.bool(forKey: Self.keyGuardKey)
        }
        if defaults.object(forKey: Self.endOnSwitchKey) != nil {
            settings.endOnAppSwitch = defaults.bool(forKey: Self.endOnSwitchKey)
        }
        if let rawLang = defaults.string(forKey: Self.languageKey),
           let language = AppLanguage(rawValue: rawLang) {
            settings.language = language
        }
        settings.completedSessionsCount = max(0, defaults.integer(forKey: Self.completedCountKey))
        if let ts = defaults.object(forKey: Self.lastCleanedKey) as? Double, ts > 0 {
            settings.lastCleanedTimestamp = ts
        }

        return settings
    }

    public func save(_ settings: ScreenCareSettings) {
        defaults.set(settings.defaultSurface.rawValue, forKey: Self.surfaceKey)
        defaults.set(settings.defaultDuration.rawValue, forKey: Self.durationKey)
        defaults.set(settings.foregroundKeyGuardEnabled, forKey: Self.keyGuardKey)
        defaults.set(settings.endOnAppSwitch, forKey: Self.endOnSwitchKey)
        defaults.set(settings.language.rawValue, forKey: Self.languageKey)
        defaults.set(max(0, settings.completedSessionsCount), forKey: Self.completedCountKey)
        if let ts = settings.lastCleanedTimestamp, ts > 0 {
            defaults.set(ts, forKey: Self.lastCleanedKey)
        } else {
            defaults.removeObject(forKey: Self.lastCleanedKey)
        }
    }
}
