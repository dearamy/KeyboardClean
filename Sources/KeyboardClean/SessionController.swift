import AppKit
import Carbon.HIToolbox
import Combine
import CoreGraphics
import ServiceManagement

@MainActor
final class SessionController: ObservableObject {
    enum Display: Equatable {
        case ready
        case preparing
        case locked(targets: LockTargets, shortcut: CleaningShortcut, seconds: Int, deadline: TimeInterval, holdProgress: Double)
    }

    enum Notice: Equatable {
        case accessRequired
        case tapUnavailable
        case secureInput
        case releaseKeys
        case cursorUnavailable
        case hudUnavailable
        case touchBarUnavailable
        case focusLost
        case interrupted
        case login(String)

        var showsPermissionControls: Bool {
            self == .accessRequired || self == .tapUnavailable
        }

        var message: String {
            switch self {
            case .accessRequired:
                return "Approve KeyboardClean in the macOS prompt, then check again. If no prompt appears, open Privacy & Security."
            case .tapUnavailable:
                return "The full input lock couldn’t be verified. No cleaning lock was started. Check Accessibility and Input Monitoring, then reopen KeyboardClean."
            case .secureInput:
                return "Secure Keyboard Entry is active. Leave the password field or close the app using secure input, then try again."
            case .releaseKeys:
                return "Release the shortcut and any held pointer buttons, then try again."
            case .cursorUnavailable:
                return "KeyboardClean couldn’t freeze the pointer. Bring its window to the front and try again."
            case .hudUnavailable:
                return "KeyboardClean couldn’t show the cleaning window. Try again."
            case .touchBarUnavailable:
                return "The Touch Bar couldn’t be locked. Cleaning didn’t start. Stop wiping and try again."
            case .focusLost:
                return "Cleaning ended when another app became active. Your keyboard and pointer are available again."
            case .interrupted:
                return "Input lock stopped. Stop wiping — your keyboard and pointer are active again."
            case .login(let message):
                return message
            }
        }
    }

    struct PermissionCheck {
        let summary: String
        let checkedAt = Date()
    }

    @MainActor
    struct Environment {
        var uptime: () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }
        var canControlInput: () -> Bool = { InputAccess.canControlInput }
        var tapDragIssue: () -> InputAccess.TapDragIssue? = { InputAccess.tapDragIssue }
        var secureInputIsOn: () -> Bool = { InputAccess.secureInputIsOn }
        var shortcutIsReleased: (CleaningShortcut) -> Bool = { $0.isReleased }
        var canStartLock: (CleaningShortcut) -> Bool = { $0.canStartLock }
        var pointerButtonsAreReleased: () -> Bool = { InputBlocker.pointerButtonsAreReleased }
        var appIsActive: () -> Bool = { NSApp.isActive }
        var associatePointer: (Bool) -> Bool = { CGAssociateMouseAndMouseCursorPosition($0 ? 1 : 0) == .success }
        var activateApp: () -> Void = {
            if #available(macOS 14, *) {
                NSApp.activate()
            } else {
                NSApp.activate(ignoringOtherApps: true)
            }
        }
        var readLoginStatus: () -> SMAppService.Status = { SMAppService.mainApp.status }
        var writeLoginRegistration: (Bool) throws -> Void = { enabled in
            if enabled {
                try SMAppService.mainApp.register()
            } else {
                try SMAppService.mainApp.unregister()
            }
        }
        var canInstallTap: (LockTargets) -> Bool = { InputBlocker.canInstallTap(for: $0) }
    }

    enum Suspension { case sleep, displaySleep, screenLock, userSwitch }

    private enum Phase {
        case idle
        case preparing(token: UInt64, targets: LockTargets, shortcut: CleaningShortcut, until: TimeInterval)
        case locked(CleaningSession)
        case draining(KeyboardReleaseFilter)
    }

    @Published private(set) var display: Display = .ready
    @Published private(set) var notice: Notice?
    @Published private(set) var permissionCheck: PermissionCheck?
    @Published private(set) var shortcutAvailable = true
    @Published private(set) var touchBarNotice: String?
    @Published private(set) var targets: LockTargets
    @Published private(set) var shortcut: CleaningShortcut
    @Published private(set) var threeFingerMiddleClick: Bool
    @Published private(set) var middleClickUnavailable = false
    @Published private(set) var tapDragEnabled: Bool
    @Published private(set) var tapDragWindow: TapDragWindow
    @Published private(set) var tapDragIssue: InputAccess.TapDragIssue?

    @Published var isShowingSettings = false
    @Published var showingTrackpadSettings = false
    @Published private(set) var isRecordingShortcut = false
    @Published private(set) var usesEventTapForRecording = false
    @Published var recordingModifiers: CGEventFlags = []
    @Published private(set) var shortcutFeedback: String?
    @Published private(set) var shortcutFeedbackIsError = false
    @Published private(set) var lockGuardNotice = false
    @Published private(set) var loginStatus: SMAppService.Status
    @Published private(set) var loginFeedback: String?

    var showWindow: (() -> Void)?
    var showWindowForSession: ((UInt64) -> Void)?
    var hideWindow: (() -> Void)?
    var focusWindowForRecording: (() -> Void)?
    var isHudVisibleForLock: (() -> Bool)?

    private static let didRequestControlAccess = "didRequestControlAccessOnLaunch"
    private let settingsStore: SettingsStore
    private let blocker: InputBlocking
    private let trackpad: TrackpadMonitoring
    private var suspensions: Set<Suspension> = []
    private var isStopped = false
    private let touchBarLock: TouchBarLock
    private let hotKey: HotKeyRegistering
    private let environment: Environment
    private var phase: Phase = .idle
    private var timer: Timer?
    private var timerInterval: TimeInterval = 0
    private var keepDisplayAwake: NSObjectProtocol?
    private var cursorIsFrozen = false
    private var nextHealthCheck: TimeInterval = 0
    private var nextShortcutRetry: TimeInterval = 0
    private var nextSessionToken: UInt64 = 0
    private var confirmedHudToken: UInt64 = 0
    private var recordingSwallowedKey: CGKeyCode?
    private var recordingSwallowDeadline: TimeInterval = 0
    private var recordingPendingStop = false

    private var now: TimeInterval { environment.uptime() }

    var activeTargets: LockTargets {
        switch phase {
        case .preparing(_, let targets, _, _): return targets
        case .locked(let session): return session.targets
        case .idle, .draining: return targets
        }
    }

    var hasTouchBarDisplay: Bool { touchBarLock.hasTouchBarDisplay }
    var needsLocalRecordingMonitor: Bool { isRecordingShortcut && !usesEventTapForRecording }

    private var hasRecordingSession: Bool {
        isRecordingShortcut || recordingPendingStop || usesEventTapForRecording
    }

    var canStart: Bool {
        if case .idle = phase { return !isStopped }
        return false
    }

    var canEnd: Bool {
        switch phase {
        case .preparing, .locked: return true
        case .idle, .draining: return false
        }
    }

    var canResetShortcut: Bool {
        shortcut != .defaultLock
    }

    init(
        settingsStore: SettingsStore = SettingsStore(),
        touchBarLock: TouchBarLock? = nil,
        blocker: InputBlocking = InputBlocker(),
        trackpad: TrackpadMonitoring = TrackpadMonitor(),
        hotKey: HotKeyRegistering = HotKeyManager(),
        environment: Environment? = nil
    ) {
        self.settingsStore = settingsStore
        self.touchBarLock = touchBarLock ?? TouchBarLock()
        self.blocker = blocker
        self.trackpad = trackpad
        self.hotKey = hotKey
        let environment = environment ?? Environment()
        self.environment = environment
        loginStatus = environment.readLoginStatus()
        let loaded = settingsStore.load()
        targets = loaded.targets
        shortcut = loaded.shortcut
        threeFingerMiddleClick = loaded.threeFingerMiddleClick
        tapDragEnabled = loaded.tapDragEnabled
        tapDragWindow = loaded.tapDragWindow

        hotKey.onPress = { [weak self] in self?.startCleaningFromShortcut() }
        hotKey.onRecordedExistingPress = { [weak self] in
            guard let self, self.isRecordingShortcut else { return }
            self.cancelShortcutRecording(feedback: "Shortcut kept (\(self.shortcut.label)).", isError: false)
        }
        blocker.shouldSuppress = { [weak self] input in self?.filter(input) ?? false }
        blocker.onDisabled = { [weak self] in
            guard let self else { return }
            switch self.phase {
            case .preparing, .locked:
                self.interrupt(.interrupted)
            case .draining:
                self.reset()
            case .idle:
                if self.usesEventTapForRecording { self.cancelShortcutRecording() }
            }
        }
    }

    func beginStandby() {
        isStopped = false
        refreshLoginStatus()
        refreshTrackpad()
        rearmShortcut()
        if !environment.canControlInput() {
            notice = .accessRequired
            showWindow?()
            let defaults = UserDefaults.standard
            if !defaults.bool(forKey: Self.didRequestControlAccess) {
                defaults.set(true, forKey: Self.didRequestControlAccess)
                DispatchQueue.main.async { InputAccess.requestControlAccess() }
            }
        }
    }

    func openSettings() {
        guard canStart else { return }
        refreshTrackpad()
        lockGuardNotice = false
        shortcutFeedback = nil
        shortcutFeedbackIsError = false
        loginFeedback = nil
        refreshLoginStatus()
        isShowingSettings = true
        showWindow?()
    }

    func closeSettings() {
        if isRecordingShortcut { cancelShortcutRecording() }
        lockGuardNotice = false
        shortcutFeedback = nil
        shortcutFeedbackIsError = false
        loginFeedback = nil
        isShowingSettings = false
    }

    func setLockKeyboard(_ enabled: Bool) {
        updateTargets(LockTargets(keyboard: enabled, pointer: targets.pointer))
    }

    func setLockPointer(_ enabled: Bool) {
        updateTargets(LockTargets(keyboard: targets.keyboard, pointer: enabled))
    }

    func setMiddleClick(_ enabled: Bool) {
        guard canStart else { return }
        threeFingerMiddleClick = enabled
        settingsStore.saveMiddleClick(enabled)
        refreshTrackpad()
    }

    func setTapDrag(_ enabled: Bool) {
        guard canStart else { return }
        tapDragEnabled = enabled
        settingsStore.saveTapDrag(enabled: enabled, window: tapDragWindow)
        refreshTrackpad()
    }

    func setTapDragWindow(_ milliseconds: Int) {
        guard canStart else { return }
        let next = TapDragWindow(milliseconds: milliseconds)
        guard tapDragWindow != next else { return }
        tapDragWindow = next
        settingsStore.saveTapDrag(enabled: tapDragEnabled, window: next)
        refreshTrackpad()
    }

    func refreshTrackpad() {
        guard (threeFingerMiddleClick || tapDragEnabled), canStart, suspensions.isEmpty, !hasRecordingSession else {
            trackpad.stop()
            middleClickUnavailable = false
            tapDragIssue = nil
            return
        }
        guard environment.canControlInput() else {
            stopTrackpadForMissingAccess()
            return
        }
        tapDragIssue = tapDragEnabled ? environment.tapDragIssue() : nil
        if tapDragEnabled, tapDragIssue == nil {
            if trackpad.start(middleClick: threeFingerMiddleClick, drag: tapDragWindow) {
                middleClickUnavailable = false
                return
            }
            tapDragIssue = .access
        }
        // If filtering is unavailable keep the independent, passive middle click.
        if threeFingerMiddleClick && trackpad.start(middleClick: true, drag: nil) {
            middleClickUnavailable = false
        } else {
            trackpad.stop()
            middleClickUnavailable = threeFingerMiddleClick
        }
    }

    private func stopTrackpadForMissingAccess() {
        trackpad.stop()
        middleClickUnavailable = threeFingerMiddleClick
        tapDragIssue = tapDragEnabled ? .access : nil
    }

    private func updateTargets(_ next: LockTargets) {
        guard canStart else { return }
        guard !next.isEmpty else {
            lockGuardNotice = true
            return
        }
        lockGuardNotice = false
        guard targets != next else { return }
        targets = next
        permissionCheck = nil
        settingsStore.saveTargets(next)
    }

    func beginShortcutRecording() {
        guard canStart, isShowingSettings, suspensions.isEmpty else { return }
        trackpad.stop()
        finishRecordingCleanup(rearm: false)
        recordingModifiers = []
        shortcutFeedback = nil
        shortcutFeedbackIsError = false
        hotKey.isRecording = true
        // Focusing the panel can synchronously activate the app, refresh its
        // gestures, or cancel recording on a session change.
        isRecordingShortcut = true
        focusWindowForRecording?()
        guard isRecordingShortcut else { return }
        if environment.canControlInput() && blocker.startRecording() {
            usesEventTapForRecording = true
            ensureTimer(interval: 0.05)
        } else {
            usesEventTapForRecording = false
        }
    }

    func cancelShortcutRecording(feedback: String? = nil, isError: Bool = false) {
        isRecordingShortcut = false
        recordingModifiers = []
        shortcutFeedback = feedback
        shortcutFeedbackIsError = isError
        finishRecordingCleanup(rearm: true)
    }

    func updateRecordingModifiers(_ flags: CGEventFlags) {
        recordingModifiers = flags.intersection(CleaningShortcut.modifierMask)
        if flags.contains(.maskSecondaryFn) {
            shortcutFeedback = ShortcutValidation.disallowedModifier.message
            shortcutFeedbackIsError = true
        } else if shortcutFeedback == ShortcutValidation.disallowedModifier.message {
            shortcutFeedback = nil
            shortcutFeedbackIsError = false
        }
    }

    @discardableResult
    func handleRecordedKey(keyCode: CGKeyCode, flags: CGEventFlags) -> Bool {
        guard canStart, isRecordingShortcut else { return false }
        let validation = CleaningShortcut.validate(key: keyCode, flags: flags)
        guard validation == .valid else {
            shortcutFeedback = validation.message
            shortcutFeedbackIsError = true
            return false
        }
        let candidate = CleaningShortcut(key: keyCode, flags: flags)
        return applyShortcut(candidate, fromReset: false)
    }

    func resetShortcutToDefault() {
        guard canStart, !isRecordingShortcut, !recordingPendingStop, canResetShortcut else { return }
        _ = applyShortcut(.defaultLock, fromReset: true)
    }

    private func completeRecording(feedback: String?, isError: Bool) {
        isRecordingShortcut = false
        recordingModifiers = []
        shortcutFeedback = feedback
        shortcutFeedbackIsError = isError
        if usesEventTapForRecording && recordingSwallowedKey != nil {
            recordingPendingStop = true
            ensureTimer(interval: 0.05)
        } else {
            finishRecordingCleanup(rearm: true)
        }
    }

    private func finishRecordingCleanup(rearm: Bool) {
        recordingPendingStop = false
        recordingSwallowedKey = nil
        if usesEventTapForRecording {
            blocker.stop()
            usesEventTapForRecording = false
        }
        hotKey.isRecording = false
        if rearm, case .idle = phase {
            rearmShortcut(force: true)
            refreshTrackpad()
        }
    }

    private func applyShortcut(_ candidate: CleaningShortcut, fromReset: Bool) -> Bool {
        guard candidate.isValid else { return false }
        if candidate == shortcut, shortcutAvailable {
            completeRecording(feedback: "Shortcut kept (\(candidate.label)).", isError: false)
            return true
        }
        if hotKey.register(candidate) {
            shortcut = candidate
            shortcutAvailable = true
            nextShortcutRetry = 0
            settingsStore.saveShortcut(candidate)
            completeRecording(
                feedback: fromReset ? "Reset to \(candidate.label)." : "Saved \(candidate.label).",
                isError: false
            )
            return true
        } else {
            shortcutFeedback = fromReset
                ? "Default shortcut is currently in use by another app."
                : "That shortcut is already in use by another app."
            shortcutFeedbackIsError = true
            return false
        }
    }

    func refreshLoginStatus() {
        loginStatus = environment.readLoginStatus()
    }

    var isLaunchAtLoginEnabled: Bool {
        loginStatus == .enabled || loginStatus == .requiresApproval
    }

    var needsLoginItemsApproval: Bool {
        loginStatus == .requiresApproval
    }

    func setLaunchAtLogin(_ enabled: Bool) {
        loginFeedback = nil
        do {
            try environment.writeLoginRegistration(enabled)
            refreshLoginStatus()
            if enabled, loginStatus == .requiresApproval {
                loginFeedback = "Allow KeyboardClean in System Settings › General › Login Items."
            }
        } catch {
            refreshLoginStatus()
            loginFeedback = "The login setting couldn’t be changed. Move KeyboardClean to Applications and try again."
        }
    }

    func openLoginItemsSettings() {
        SMAppService.openSystemSettingsLoginItems()
    }

    func confirmHudVisible(for token: UInt64) {
        guard token != 0,
              case let .preparing(currentToken, _, _, _) = phase,
              currentToken == token else {
            return
        }
        if let check = isHudVisibleForLock, !check() {
            return
        }
        confirmedHudToken = token
        tick()
    }

    func startCleaning() {
        startCleaning(targets: targets)
    }

    private func startCleaningFromShortcut() {
        startCleaning(targets: targets.shortcutTargets)
    }

    private func startCleaning(targets sessionTargets: LockTargets) {
        guard canStart, !sessionTargets.isEmpty else { return }
        if hasRecordingSession {
            cancelShortcutRecording()
        }
        isShowingSettings = false
        notice = nil
        permissionCheck = nil
        guard environment.canControlInput() else {
            stopTrackpadForMissingAccess()
            showNotice(.accessRequired)
            return
        }
        guard !environment.secureInputIsOn() else {
            showNotice(.secureInput)
            return
        }

        let sessionShortcut = shortcut
        nextSessionToken &+= 1
        if nextSessionToken == 0 { nextSessionToken = 1 }
        let token = nextSessionToken
        confirmedHudToken = 0
        trackpad.stop()
        phase = .preparing(token: token, targets: sessionTargets, shortcut: sessionShortcut, until: now + 3)
        setDisplay(.preparing)
        if let showWindowForSession {
            showWindowForSession(token)
        } else {
            showWindow?()
            confirmedHudToken = token
        }
        if sessionTargets.includesKeyboard && sessionTargets.includesPointer {
            environment.activateApp()
        }
        tick()
        if canEnd { ensureTimer(interval: 0.05) }
    }

    func endFromWindow() {
        switch phase {
        case .preparing:
            reset()
            hideWindow?()
        case .locked(let session):
            beginRelease(of: session)
        case .idle, .draining:
            if hasRecordingSession {
                cancelShortcutRecording()
            }
            isShowingSettings = false
            hideWindow?()
        }
    }

    func endForSessionChange(_ reason: Suspension = .userSwitch) {
        suspensions.insert(reason)
        trackpad.stop()
        if hasRecordingSession {
            cancelShortcutRecording()
        }
        guard !canStart else { return }
        reset()
        hideWindow?()
    }

    func resumeAfterSessionChange(_ reason: Suspension) {
        suspensions.remove(reason)
        refreshTrackpad()
    }

    func endOnDeactivation() {
        // Reconnect the cursor before Core Graphics takes away foreground access (full lock only).
        if cursorIsFrozen {
            reset()
            notice = .focusLost
        }
    }

    func checkPermissionAgain() {
        guard canStart else { return }
        refreshTrackpad()
        if !environment.canControlInput() {
            notice = .accessRequired
            permissionCheck = PermissionCheck(summary: "macOS still hasn’t authorized this copy.")
        } else if environment.secureInputIsOn() {
            notice = .secureInput
            permissionCheck = PermissionCheck(summary: "Permission granted. Secure Keyboard Entry is active.")
        } else if environment.canInstallTap(targets) {
            notice = nil
            permissionCheck = PermissionCheck(summary: "Permission verified. Ready to clean.")
        } else {
            notice = .tapUnavailable
            permissionCheck = PermissionCheck(summary: "macOS still won’t start the input lock.")
        }
        rearmShortcut(force: true)
    }

    func showNotice(_ notice: Notice) {
        permissionCheck = nil
        isShowingSettings = false
        self.notice = notice
        showWindow?()
    }

    func stop() {
        isStopped = true
        trackpad.stop()
        isRecordingShortcut = false
        recordingModifiers = []
        finishRecordingCleanup(rearm: false)
        releasePointerAndTouchBar()
        blocker.stop()
        endDisplayActivity()
        hotKey.isRecording = false
        hotKey.unregister()
        stopTimer()
        phase = .idle
        setDisplay(.ready)
    }

    func tick() {
        let time = now
        switch phase {
        case .idle:
            if usesEventTapForRecording {
                if !blocker.isActive || !environment.appIsActive() {
                    cancelShortcutRecording()
                } else if recordingPendingStop && (recordingSwallowedKey == nil || time >= recordingSwallowDeadline) {
                    finishRecordingCleanup(rearm: true)
                } else if !recordingPendingStop, recordingSwallowedKey != nil, time >= recordingSwallowDeadline {
                    recordingSwallowedKey = nil
                }
                return
            }
            rearmShortcut()
        case let .preparing(token, sessionTargets, sessionShortcut, deadline):
            let hudReady: Bool
            if let liveCheck = isHudVisibleForLock {
                // Re-verify live visibility, active Space & non-occlusion immediately before locking,
                // throughout the entire 3s preparation deadline!
                let visibleNow = liveCheck()
                if visibleNow { confirmedHudToken = token }
                hudReady = visibleNow
            } else {
                hudReady = (confirmedHudToken == token)
            }
            let released = environment.canStartLock(sessionShortcut)
                && (!sessionTargets.includesPointer || environment.pointerButtonsAreReleased())
            let needsForeground = sessionTargets.includesKeyboard && sessionTargets.includesPointer
            // Re-sample elapsed time right after live HUD/input checks before acquiring hooks!
            let acquireTime = now
            if acquireTime >= deadline {
                if !hudReady {
                    interrupt(.hudUnavailable)
                } else {
                    interrupt(released ? .cursorUnavailable : .releaseKeys)
                }
            } else if hudReady && released && (!needsForeground || environment.appIsActive()) {
                startBlocking(token: token, targets: sessionTargets, shortcut: sessionShortcut, deadline: deadline)
            }
        case .locked(let session):
            guard blocker.isActive else {
                interrupt(.interrupted)
                return
            }
            if let isHudVisibleForLock, !isHudVisibleForLock() {
                interrupt(.interrupted)
                return
            }
            if time >= nextHealthCheck {
                nextHealthCheck = time + 0.5
                if !environment.canControlInput() {
                    interrupt(.accessRequired)
                    return
                }
                if environment.secureInputIsOn() {
                    interrupt(.secureInput)
                    return
                }
            }
            if let reason = session.endReason(at: time) {
                _ = reason
                beginRelease(of: session)
            } else {
                setDisplay(.locked(
                    targets: session.targets,
                    shortcut: session.shortcut,
                    seconds: session.secondsRemaining(at: time),
                    deadline: session.deadline,
                    holdProgress: session.holdProgress(at: time)
                ))
            }
        case .draining(let filter):
            if filter.isFinished(at: time) || !blocker.isActive {
                reset()
            }
        }
    }

    private func startBlocking(token: UInt64,
                               targets sessionTargets: LockTargets,
                               shortcut sessionShortcut: CleaningShortcut,
                               deadline: TimeInterval) {
        hotKey.unregister()
        guard !environment.secureInputIsOn() else {
            interrupt(.secureInput)
            return
        }
        var expiredBeforeTap = false
        let started = blocker.start(targets: sessionTargets) { [self] in
            if self.now >= deadline {
                expiredBeforeTap = true
                return false
            }
            return true
        }
        guard started else {
            interrupt(expiredBeforeTap ? .releaseKeys : (environment.canControlInput() ? .tapUnavailable : .accessRequired))
            return
        }
        if sessionTargets.includesPointer {
            guard now < deadline else {
                interrupt(.releaseKeys)
                return
            }
            if sessionTargets.includesKeyboard {
                guard environment.appIsActive(), environment.associatePointer(false) else {
                    interrupt(.cursorUnavailable)
                    return
                }
                cursorIsFrozen = true
                guard now < deadline else {
                    interrupt(.releaseKeys)
                    return
                }
            }
            blocker.suppressPointer = true
        }
        // Acquire / clear Touch Bar lock BEFORE committing `.locked`, checking deadline before & after presentation!
        var expiredBeforeTouchBar = false
        let pendingTouchBarNotice: String?
        if sessionTargets.includesTouchBar {
            let touchBarResult = touchBarLock.start { [self] in
                if self.now >= deadline {
                    expiredBeforeTouchBar = true
                    return false
                }
                return true
            }
            guard case .preparing(let activeToken, _, _, _) = phase, activeToken == token else {
                releasePointerAndTouchBar()
                blocker.stop()
                return
            }
            if expiredBeforeTouchBar || now >= deadline {
                // `interrupt` calls `reset()`, dismissing any bar presented and releasing cursor + event tap.
                interrupt(.releaseKeys)
                return
            }
            guard touchBarResult != .unavailable else {
                interrupt(.touchBarUnavailable)
                return
            }
            pendingTouchBarNotice = nil
        } else {
            let stopped = touchBarLock.stop()
            guard case .preparing(let activeToken, _, _, _) = phase, activeToken == token else {
                releasePointerAndTouchBar()
                blocker.stop()
                return
            }
            if now >= deadline {
                interrupt(.releaseKeys)
                return
            }
            // Do not clear a lingering restore failure from an earlier keyboard session unless dismissal succeeds now.
            pendingTouchBarNotice = stopped ? nil : "Touch Bar couldn't be restored. Quit KeyboardClean."
        }
        guard blocker.isActive,
              isHudVisibleForLock?() ?? true,
              !sessionTargets.includesKeyboard || !sessionTargets.includesPointer || environment.appIsActive() else {
            interrupt(.interrupted)
            return
        }
        guard environment.canControlInput(), !environment.secureInputIsOn() else {
            interrupt(environment.canControlInput() ? .secureInput : .accessRequired)
            return
        }
        guard environment.canStartLock(sessionShortcut),
              !sessionTargets.includesPointer || environment.pointerButtonsAreReleased() else {
            interrupt(.releaseKeys)
            return
        }
        let lockTime = now
        guard lockTime < deadline else {
            interrupt(.releaseKeys)
            return
        }
        touchBarNotice = pendingTouchBarNotice
        let session = CleaningSession(startedAt: lockTime, targets: sessionTargets, shortcut: sessionShortcut)
        phase = .locked(session)
        nextHealthCheck = lockTime
        keepDisplayAwake = ProcessInfo.processInfo.beginActivity(
            options: [.idleDisplaySleepDisabled, .idleSystemSleepDisabled],
            reason: "KeyboardClean countdown is visible"
        )
        setDisplay(.locked(
            targets: sessionTargets,
            shortcut: sessionShortcut,
            seconds: session.secondsRemaining(at: lockTime),
            deadline: session.deadline,
            holdProgress: session.holdProgress(at: lockTime)
        ))
    }

    private func filter(_ event: KeyboardInput) -> Bool {
        let time = now
        switch phase {
        case .locked(var session):
            let suppress = session.receive(event, at: time)
            phase = .locked(session)
            return suppress
        case .draining(var filter):
            let suppress = filter.suppresses(event, at: time)
            phase = .draining(filter)
            return suppress
        case .idle:
            guard usesEventTapForRecording && (isRecordingShortcut || recordingPendingStop) else {
                return false
            }
            return filterRecordingEvent(event, at: time)
        case .preparing(_, let targets, _, _):
            // The tap may run while Touch Bar presentation is still completing.
            return targets.includesKeyboard
        }
    }

    private func filterRecordingEvent(_ event: KeyboardInput, at time: TimeInterval) -> Bool {
        guard environment.appIsActive() else {
            cancelShortcutRecording()
            return false
        }
        if recordingPendingStop {
            switch event {
            case let .down(key, _, _):
                if key == recordingSwallowedKey {
                    recordingSwallowDeadline = time + KeyboardReleaseFilter.inactivityTimeout
                    return true
                }
                return false
            case let .up(key):
                if key == recordingSwallowedKey {
                    recordingSwallowedKey = nil
                    finishRecordingCleanup(rearm: true)
                    return true
                }
                return false
            case .modifiers, .media:
                return false
            }
        }

        switch event {
        case let .modifiers(flags):
            updateRecordingModifiers(flags)
            return false
        case let .up(key):
            if key == recordingSwallowedKey {
                recordingSwallowedKey = nil
                return true
            }
            return false
        case let .down(key, flags, repeated):
            if key == recordingSwallowedKey {
                recordingSwallowDeadline = time + KeyboardReleaseFilter.inactivityTimeout
                return true
            }
            if repeated { return false }
            if key == CGKeyCode(kVK_Escape) {
                recordingSwallowedKey = key
                recordingSwallowDeadline = time + KeyboardReleaseFilter.inactivityTimeout
                completeRecording(feedback: nil, isError: false)
                return true
            }
            // Swallow candidate key before Carbon dispatches it to another app or our own hotkey.
            recordingSwallowedKey = key
            recordingSwallowDeadline = time + KeyboardReleaseFilter.inactivityTimeout
            updateRecordingModifiers(flags)
            _ = handleRecordedKey(keyCode: key, flags: flags)
            return true
        case .media:
            return false
        }
    }

    private func beginRelease(of session: CleaningSession) {
        releasePointerAndTouchBar()
        endDisplayActivity()
        let time = now
        let filter = session.releaseFilter(at: time)
        if blocker.isActive && !filter.isFinished(at: time) {
            phase = .draining(filter)
            setDisplay(.ready)
            ensureTimer(interval: 0.05)
        } else {
            reset()
        }
        if touchBarNotice == nil { hideWindow?() }
    }

    private func interrupt(_ notice: Notice) {
        reset()
        showNotice(notice)
    }

    private func reset() {
        releasePointerAndTouchBar()
        blocker.stop()
        endDisplayActivity()
        phase = .idle
        setDisplay(.ready)
        rearmShortcut(force: true)
        refreshTrackpad()
    }

    private func rearmShortcut(force: Bool = false) {
        guard canStart, !hasRecordingSession else {
            return
        }
        guard environment.shortcutIsReleased(shortcut) else {
            ensureTimer(interval: 0.05)
            return
        }
        let time = now
        if !force && !shortcutAvailable && time < nextShortcutRetry {
            ensureTimer(interval: 1.0)
            return
        }
        let registered = hotKey.register(shortcut)
        if shortcutAvailable != registered { shortcutAvailable = registered }
        if registered {
            nextShortcutRetry = 0
            stopTimer()
        } else {
            nextShortcutRetry = time + 1.0
            ensureTimer(interval: 1.0)
        }
    }

    private func setDisplay(_ value: Display) {
        if display != value { display = value }
    }

    private func ensureTimer(interval: TimeInterval = 0.05) {
        if timer != nil && timerInterval == interval { return }
        stopTimer()
        timerInterval = interval
        let timer = Timer(timeInterval: interval, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        self.timer = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    private func stopTimer() {
        timer?.invalidate()
        timer = nil
        timerInterval = 0
    }

    private func endDisplayActivity() {
        if let keepDisplayAwake {
            ProcessInfo.processInfo.endActivity(keepDisplayAwake)
            self.keepDisplayAwake = nil
        }
    }

    private func releasePointerAndTouchBar() {
        blocker.suppressPointer = false
        if cursorIsFrozen {
            _ = environment.associatePointer(true)
            cursorIsFrozen = false
        }
        touchBarNotice = touchBarLock.stop() ? nil : "Touch Bar couldn't be restored. Quit KeyboardClean."
    }
}
