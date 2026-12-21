import AppKit
import Combine
import Foundation
import KeyboardCleanCore
import ServiceManagement

@MainActor
final class ScreenCareController: ObservableObject {
    @Published private(set) var displays: [DisplayDescriptor] = []
    @Published var selectedDisplayTarget: DisplayTarget = .allDisplays
    @Published var selectedSurface: InspectionSurface
    @Published var selectedDuration: CleaningDurationPreset
    @Published var foregroundKeyGuardEnabled: Bool
    @Published var endOnAppSwitch: Bool
    @Published var language: AppLanguage
    @Published private(set) var completedSessionsCount: Int
    @Published private(set) var lastCleanedDate: Date?

    @Published private(set) var activeSession: ScreenCareSession?
    @Published var isShowingSettings = false
    @Published private(set) var loginStatus: SMAppService.Status
    @Published private(set) var loginFeedback: String?

    typealias ExpirationTimerCancel = () -> Void
    typealias ExpirationTimerScheduler = (TimeInterval, @escaping @MainActor () -> Void) -> ExpirationTimerCancel

    static let minimumTimerInterval: TimeInterval = 0.01

    var onStartOverlay: (([UInt32]) -> Bool)?
    var onEndOverlay: ((Bool) -> Void)?

    private let settingsStore: ScreenCareSettingsStore
    private let clock: () -> TimeInterval
    private let isAppActive: @MainActor () -> Bool
    private let scheduleExpirationTimer: ExpirationTimerScheduler
    private let readLoginStatus: () -> SMAppService.Status
    private let writeLoginRegistration: (Bool) throws -> Void
    private var activeTargetDisplayIDs: Set<UInt32> = []
    private var activeTargetSnapshot: [DisplayDescriptor] = []
    private var overlayPresented = false
    private(set) var sessionGeneration: UInt64 = 0
    private var nextTimerToken: UInt64 = 0
    private var activeTimerToken: UInt64?
    private var expirationTimerCancel: ExpirationTimerCancel?
    private var localKeyMonitor: Any?
    private var keepDisplayAwake: NSObjectProtocol?

    var sessionTime: TimeInterval { clock() }

    var isCleaning: Bool { activeSession != nil }
    var hasActiveExpirationTimer: Bool { expirationTimerCancel != nil }
    var hasLocalKeyMonitor: Bool { localKeyMonitor != nil }
    var hasDisplayAwakeActivity: Bool { keepDisplayAwake != nil }

    var isChinese: Bool {
        language.resolvedIsChinese()
    }

    var isLaunchAtLoginEnabled: Bool {
        loginStatus == .enabled
    }

    var needsLoginItemsApproval: Bool {
        loginStatus == .requiresApproval
    }

    init(
        settingsStore: ScreenCareSettingsStore = ScreenCareSettingsStore(),
        clock: @escaping () -> TimeInterval = { ProcessInfo.processInfo.systemUptime },
        isAppActive: @escaping @MainActor () -> Bool = { NSApp.isActive },
        scheduleExpirationTimer: @escaping ExpirationTimerScheduler = ScreenCareController.defaultExpirationTimerScheduler,
        readLoginStatus: @escaping () -> SMAppService.Status = { SMAppService.mainApp.status },
        writeLoginRegistration: @escaping (Bool) throws -> Void = { enabled in
            if enabled {
                try SMAppService.mainApp.register()
            } else {
                try SMAppService.mainApp.unregister()
            }
        }
    ) {
        self.settingsStore = settingsStore
        self.clock = clock
        self.isAppActive = isAppActive
        self.scheduleExpirationTimer = scheduleExpirationTimer
        self.readLoginStatus = readLoginStatus
        self.writeLoginRegistration = writeLoginRegistration
        self.loginStatus = readLoginStatus()

        let loaded = settingsStore.load()
        self.selectedSurface = loaded.defaultSurface
        self.selectedDuration = loaded.defaultDuration
        self.foregroundKeyGuardEnabled = loaded.foregroundKeyGuardEnabled
        self.endOnAppSwitch = loaded.endOnAppSwitch
        self.language = loaded.language
        self.completedSessionsCount = loaded.completedSessionsCount
        self.lastCleanedDate = loaded.lastCleanedTimestamp.map(Date.init(timeIntervalSince1970:))

        refreshDisplays()
    }

    // MARK: - Display Discovery

    func refreshDisplays(using descriptors: [DisplayDescriptor]? = nil, geometryChanged: Bool = false) {
        let resolved = descriptors ?? Self.currentSystemDisplays()
        displays = resolved

        let resolvedIDs = Set(resolved.map(\.id))
        if isCleaning {
            let currentTargets = resolved.filter { activeTargetDisplayIDs.contains($0.id) }
            let missingTarget = !activeTargetDisplayIDs.isSubset(of: resolvedIDs)
            let snapshotChanged = currentTargets != activeTargetSnapshot
            if geometryChanged || missingTarget || snapshotChanged {
                // Any disconnect, resolution change, or arrangement change ends cleaning cleanly
                // so stale overlay frames can never misalign or leave uncovered gaps.
                endCleaning(completed: false, reopenControlWindow: false)
            }
        }

        if case .single(let id) = selectedDisplayTarget,
           !resolvedIDs.contains(id) {
            selectedDisplayTarget = .allDisplays
        }
    }

    static func currentSystemDisplays() -> [DisplayDescriptor] {
        let screens = NSScreen.screens
        let mainScreen = NSScreen.main
        return screens.enumerated().map { index, screen in
            let id = screenDisplayID(screen) ?? UInt32(index + 1)
            let width = Int(screen.frame.width.rounded())
            let height = Int(screen.frame.height.rounded())
            let isMain = (screen == mainScreen) || (mainScreen == nil && index == 0)
            let name = screen.localizedName.isEmpty ? "Display \(index + 1)" : screen.localizedName
            return DisplayDescriptor(
                id: id,
                name: name,
                width: width,
                height: height,
                isMain: isMain
            )
        }
    }

    static func screenDisplayID(_ screen: NSScreen) -> UInt32? {
        guard let number = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber else {
            return nil
        }
        return number.uint32Value
    }

    // MARK: - Settings Persistence

    func selectSurface(_ surface: InspectionSurface) {
        selectedSurface = surface
        if var session = activeSession {
            session.surface = surface
            activeSession = session
        }
        persistSettings()
    }

    func selectDuration(_ duration: CleaningDurationPreset) {
        selectedDuration = duration
        persistSettings()
    }

    func setForegroundKeyGuard(_ enabled: Bool) {
        foregroundKeyGuardEnabled = enabled
        persistSettings()
    }

    func setEndOnAppSwitch(_ enabled: Bool) {
        endOnAppSwitch = enabled
        persistSettings()
    }

    func setLanguage(_ next: AppLanguage) {
        language = next
        persistSettings()
    }

    func refreshLoginStatus(clearFeedback: Bool = true) {
        loginStatus = readLoginStatus()
        if clearFeedback, loginStatus != .requiresApproval {
            loginFeedback = nil
        }
    }

    func setLaunchAtLogin(_ enabled: Bool) {
        loginFeedback = nil
        var didFail = false
        do {
            try writeLoginRegistration(enabled)
        } catch {
            didFail = true
            loginFeedback = isChinese
                ? "无法更新登录项，请在“系统设置 › 通用 › 登录项”中查看。"
                : "Could not update Login Items. Check System Settings › General › Login Items."
        }
        refreshLoginStatus(clearFeedback: !didFail)
    }

    func openLoginItemsSettings() {
        SMAppService.openSystemSettingsLoginItems()
    }

    private func persistSettings() {
        let snapshot = ScreenCareSettings(
            defaultSurface: selectedSurface,
            defaultDuration: selectedDuration,
            foregroundKeyGuardEnabled: foregroundKeyGuardEnabled,
            endOnAppSwitch: endOnAppSwitch,
            language: language,
            completedSessionsCount: completedSessionsCount,
            lastCleanedTimestamp: lastCleanedDate?.timeIntervalSince1970
        )
        settingsStore.save(snapshot)
    }

    // MARK: - Cleaning Session Lifecycle

    func startCleaning() {
        guard activeSession == nil else { return }
        if displays.isEmpty {
            refreshDisplays()
        }
        let targetIDs = selectedDisplayTarget.resolvedDisplayIDs(from: displays)
        guard !targetIDs.isEmpty else { return }

        sessionGeneration &+= 1
        let generation = sessionGeneration

        activeTargetDisplayIDs = Set(targetIDs)
        activeTargetSnapshot = displays.filter { activeTargetDisplayIDs.contains($0.id) }
        let startedAt = clock()
        activeSession = ScreenCareSession(
            surface: selectedSurface,
            durationPreset: selectedDuration,
            startedAt: startedAt
        )

        let presented = onStartOverlay?(targetIDs) ?? true
        guard sessionGeneration == generation, activeSession != nil else { return }

        guard presented else {
            clearSession()
            return
        }

        overlayPresented = true
        isShowingSettings = false
        beginDisplayActivity()
        installLocalKeyMonitor()
        scheduleExpirationTimerIfNeeded(for: generation)
    }

    func endCleaning(completed: Bool = false, reopenControlWindow: Bool = true) {
        guard let session = activeSession else { return }
        // AppKit can interrupt a start while the windows are still being presented.
        let shouldCount = overlayPresented && (completed || session.elapsedSeconds(at: clock()) >= 5)
        let shouldReopen = overlayPresented && reopenControlWindow
        clearSession()
        onEndOverlay?(shouldReopen)

        if shouldCount {
            completedSessionsCount += 1
            lastCleanedDate = Date()
            persistSettings()
        }
    }

    private func clearSession() {
        sessionGeneration &+= 1
        overlayPresented = false
        activeSession = nil
        activeTargetDisplayIDs.removeAll()
        activeTargetSnapshot.removeAll()
        stopSessionTimer()
        removeLocalKeyMonitor()
        endDisplayActivity()
    }

    func handleApplicationDidResignActive() {
        guard isCleaning, endOnAppSwitch else { return }
        endCleaning(completed: false, reopenControlWindow: false)
    }

    func handleSystemSessionChange() {
        guard isCleaning else { return }
        endCleaning(completed: false, reopenControlWindow: false)
    }

    func setControlsVisible(_ visible: Bool) {
        guard var session = activeSession, session.controlsVisible != visible else { return }
        session.controlsVisible = visible
        activeSession = session
    }

    func toggleControlsVisible() {
        guard let session = activeSession else { return }
        setControlsVisible(!session.controlsVisible)
    }

    func cyclePrimarySurface() {
        let all = InspectionSurface.allCases
        guard let index = all.firstIndex(of: selectedSurface) else { return }
        let next = all[(index + 1) % all.count]
        selectSurface(next)
    }

    /// Exposed for unit tests to drive timestamp-based expiration cleanly.
    func tick(now overrideNow: TimeInterval? = nil) {
        guard let session = activeSession else {
            stopSessionTimer()
            return
        }
        let current = overrideNow ?? clock()
        if session.isExpired(at: current) {
            // Only reopen the control panel when Screen Care is currently the active app;
            // background timeout must never steal focus back from another app.
            endCleaning(completed: true, reopenControlWindow: isAppActive())
        }
    }

    /// Evaluates a local keyDown event. Returns `true` if the event should be absorbed.
    @discardableResult
    func handleLocalKeyDown(
        keyCode: UInt16,
        modifierFlags: NSEvent.ModifierFlags,
        charactersIgnoringModifiers: String?
    ) -> Bool {
        guard var session = activeSession else { return false }
        let action = ForegroundKeyGuard.evaluate(
            keyCode: keyCode,
            hasCommand: modifierFlags.contains(.command),
            hasControl: modifierFlags.contains(.control),
            hasOption: modifierFlags.contains(.option),
            charactersIgnoringModifiers: charactersIgnoringModifiers,
            guardEnabled: foregroundKeyGuardEnabled
        )
        switch action {
        case .exitCleaning:
            endCleaning(completed: false)
            return true
        case .passThrough:
            return false
        case .absorb:
            session.recordAbsorbedKey()
            activeSession = session
            return true
        }
    }

    // MARK: - Private Monitors & Timers

    private func installLocalKeyMonitor() {
        removeLocalKeyMonitor()
        localKeyMonitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown]) { [weak self] event in
            guard let self else { return event }
            let absorbed = self.handleLocalKeyDown(
                keyCode: event.keyCode,
                modifierFlags: event.modifierFlags,
                charactersIgnoringModifiers: event.charactersIgnoringModifiers
            )
            return absorbed ? nil : event
        }
    }

    private func removeLocalKeyMonitor() {
        if let localKeyMonitor {
            NSEvent.removeMonitor(localKeyMonitor)
            self.localKeyMonitor = nil
        }
    }

    nonisolated static func defaultExpirationTimerScheduler(
        delay: TimeInterval,
        fire: @escaping @MainActor () -> Void
    ) -> ExpirationTimerCancel {
        let timer = Timer(timeInterval: delay, repeats: false) { _ in
            MainActor.assumeIsolated { fire() }
        }
        RunLoop.main.add(timer, forMode: .common)
        return {
            timer.invalidate()
        }
    }

    private func scheduleExpirationTimerIfNeeded(for generation: UInt64) {
        stopSessionTimer()
        guard sessionGeneration == generation,
              let session = activeSession,
              let deadline = session.deadline else {
            return
        }

        let current = clock()
        if session.isExpired(at: current) {
            endCleaning(completed: true, reopenControlWindow: isAppActive())
            return
        }

        let delay = max(Self.minimumTimerInterval, deadline - current)
        nextTimerToken &+= 1
        let token = nextTimerToken
        activeTimerToken = token

        let cancel = scheduleExpirationTimer(delay) { [weak self] in
            self?.handleScheduledExpiration(generation: generation, timerToken: token)
        }
        if sessionGeneration == generation && activeTimerToken == token {
            expirationTimerCancel = cancel
        } else {
            cancel()
        }
    }

    private func handleScheduledExpiration(generation: UInt64, timerToken: UInt64) {
        guard sessionGeneration == generation,
              activeTimerToken == timerToken,
              let session = activeSession else {
            return
        }

        stopSessionTimer()

        let current = clock()
        if session.isExpired(at: current) {
            endCleaning(completed: true, reopenControlWindow: isAppActive())
        } else {
            scheduleExpirationTimerIfNeeded(for: generation)
        }
    }

    private func stopSessionTimer() {
        activeTimerToken = nil
        let cancel = expirationTimerCancel
        expirationTimerCancel = nil
        cancel?()
    }

    private func beginDisplayActivity() {
        endDisplayActivity()
        keepDisplayAwake = ProcessInfo.processInfo.beginActivity(
            options: [.idleDisplaySleepDisabled, .userInitiatedAllowingIdleSystemSleep],
            reason: "Active screen cleaning session"
        )
    }

    private func endDisplayActivity() {
        if let keepDisplayAwake {
            ProcessInfo.processInfo.endActivity(keepDisplayAwake)
            self.keepDisplayAwake = nil
        }
    }
}
