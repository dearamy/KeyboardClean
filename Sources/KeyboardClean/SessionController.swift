import AppKit
import Combine
import CoreGraphics

@MainActor
final class SessionController: ObservableObject {
    enum Display: Equatable {
        case ready
        case preparing
        case locked(mode: CleaningMode, seconds: Int, holdProgress: Double)
    }

    enum Notice: Equatable {
        case accessRequired
        case tapUnavailable
        case secureInput
        case releaseKeys
        case cursorUnavailable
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
                return "macOS didn’t allow the selected input lock. Check Accessibility and Input Monitoring, then reopen KeyboardClean."
            case .secureInput:
                return "Secure Keyboard Entry is active. Leave the password field or close the app using secure input, then try again."
            case .releaseKeys:
                return "Release the shortcut and any held pointer buttons, then try again."
            case .cursorUnavailable:
                return "KeyboardClean couldn’t freeze the pointer. Bring its window to the front and try again."
            case .focusLost:
                return "Cleaning ended when another app became active. Your keyboard and pointer are available again."
            case .interrupted:
                return "Cleaning mode stopped. Input is available again."
            case .login(let message):
                return message
            }
        }
    }

    struct PermissionCheck {
        let summary: String
        let checkedAt = Date()
    }

    private enum Phase {
        case idle
        case preparing(mode: CleaningMode, until: TimeInterval)
        case locked(CleaningSession)
        case draining(KeyboardReleaseFilter)
    }

    @Published private(set) var display: Display = .ready
    @Published private(set) var notice: Notice?
    @Published private(set) var permissionCheck: PermissionCheck?
    @Published private(set) var shortcutAvailable = true
    @Published private(set) var mode: CleaningMode

    var showWindow: (() -> Void)?
    var hideWindow: (() -> Void)?

    private static let pointerPreference = "lockTrackpadAndMouse"
    private static let didRequestControlAccess = "didRequestControlAccessOnLaunch"
    private let blocker = InputBlocker()
    private let hotKey = HotKeyManager()
    private var phase: Phase = .idle
    private var timer: Timer?
    private var keepDisplayAwake: NSObjectProtocol?
    private var cursorIsFrozen = false
    private var nextHealthCheck: TimeInterval = 0

    private var now: TimeInterval { ProcessInfo.processInfo.systemUptime }

    var canStart: Bool {
        if case .idle = phase { return true }
        return false
    }

    var canEnd: Bool {
        switch phase {
        case .preparing, .locked: return true
        case .idle, .draining: return false
        }
    }

    init() {
        let includesPointer = UserDefaults.standard.object(forKey: Self.pointerPreference) as? Bool ?? true
        mode = includesPointer ? .keyboardAndPointer : .keyboardOnly
        hotKey.onPress = { [weak self] in self?.startCleaning() }
        blocker.shouldSuppress = { [weak self] input in self?.filter(input) ?? false }
    }

    func beginStandby() {
        rearmShortcut()
        if !InputAccess.canControlInput {
            notice = .accessRequired
            showWindow?()
            let defaults = UserDefaults.standard
            if !defaults.bool(forKey: Self.didRequestControlAccess) {
                defaults.set(true, forKey: Self.didRequestControlAccess)
                DispatchQueue.main.async { InputAccess.requestControlAccess() }
            }
        }
    }

    func setPointerLock(_ includesPointer: Bool) {
        guard canStart else { return }
        mode = includesPointer ? .keyboardAndPointer : .keyboardOnly
        permissionCheck = nil
        UserDefaults.standard.set(includesPointer, forKey: Self.pointerPreference)
    }

    func startCleaning() {
        guard canStart else { return }
        notice = nil
        permissionCheck = nil
        guard InputAccess.canControlInput else {
            showNotice(.accessRequired)
            return
        }
        guard !InputAccess.secureInputIsOn else {
            showNotice(.secureInput)
            return
        }

        // Keep the Carbon registration until the press that started this request is released.
        phase = .preparing(mode: mode, until: now + 3)
        setDisplay(.preparing)
        showWindow?()
        if mode.includesPointer { activateForPointerLock() }
        tick()
        if canEnd { ensureTimer() }
    }

    func endFromWindow() {
        switch phase {
        case .preparing:
            reset()
            hideWindow?()
        case .locked(let session):
            beginRelease(of: session)
        case .idle, .draining:
            hideWindow?()
        }
    }

    func endForSessionChange() {
        guard !canStart else { return }
        reset()
        hideWindow?()
    }

    func endOnDeactivation() {
        // Reconnect the cursor before Core Graphics takes away foreground access.
        if cursorIsFrozen {
            reset()
            notice = .focusLost
        }
    }

    func checkPermissionAgain() {
        guard canStart else { return }
        if !InputAccess.canControlInput {
            notice = .accessRequired
            permissionCheck = PermissionCheck(summary: "macOS still hasn’t authorized this copy.")
        } else if InputAccess.secureInputIsOn {
            notice = .secureInput
            permissionCheck = PermissionCheck(summary: "Permission granted. Secure Keyboard Entry is active.")
        } else if InputBlocker.canInstallTap(for: mode) {
            notice = nil
            permissionCheck = PermissionCheck(summary: "Permission verified. Ready to clean.")
        } else {
            notice = .tapUnavailable
            permissionCheck = PermissionCheck(summary: "macOS still won’t start the input lock.")
        }
        rearmShortcut()
    }

    func showNotice(_ notice: Notice) {
        permissionCheck = nil
        self.notice = notice
        showWindow?()
    }

    func stop() {
        releasePointer()
        blocker.stop()
        endDisplayActivity()
        hotKey.unregister()
        stopTimer()
        phase = .idle
        setDisplay(.ready)
    }

    private func tick() {
        let time = now
        switch phase {
        case .idle:
            rearmShortcut()
        case .preparing(let mode, let deadline):
            let released = CleaningShortcut.canStartLock && (!mode.includesPointer || InputBlocker.pointerButtonsAreReleased)
            if released && (!mode.includesPointer || NSApp.isActive) {
                startBlocking(mode: mode, at: time)
            } else if time >= deadline {
                interrupt(released ? .cursorUnavailable : .releaseKeys)
            }
        case .locked(let session):
            guard blocker.isActive else {
                interrupt(.interrupted)
                return
            }
            if time >= nextHealthCheck {
                nextHealthCheck = time + 0.5
                if !InputAccess.canControlInput {
                    interrupt(.accessRequired)
                    return
                }
                if InputAccess.secureInputIsOn {
                    interrupt(.secureInput)
                    return
                }
            }
            if let reason = session.endReason(at: time) {
                beginRelease(of: session, endingByShortcut: reason == .shortcut)
            } else {
                setDisplay(.locked(mode: session.mode, seconds: session.secondsRemaining(at: time),
                                   holdProgress: session.holdProgress(at: time)))
            }
        case .draining(let filter):
            if filter.isFinished(at: time, shortcutReleased: CleaningShortcut.isReleased)
                || !blocker.isActive { reset() }
        }
    }

    private func startBlocking(mode: CleaningMode, at time: TimeInterval) {
        hotKey.unregister()
        guard !InputAccess.secureInputIsOn else {
            interrupt(.secureInput)
            return
        }
        guard blocker.start(mode: mode) else {
            interrupt(InputAccess.canControlInput ? .tapUnavailable : .accessRequired)
            return
        }
        if mode.includesPointer {
            guard NSApp.isActive, CGAssociateMouseAndMouseCursorPosition(0) == .success else {
                interrupt(.cursorUnavailable)
                return
            }
            cursorIsFrozen = true
            blocker.suppressPointer = true
        }
        let session = CleaningSession(startedAt: time, mode: mode)
        phase = .locked(session)
        nextHealthCheck = time
        keepDisplayAwake = ProcessInfo.processInfo.beginActivity(
            options: [.idleDisplaySleepDisabled, .idleSystemSleepDisabled],
            reason: "KeyboardClean countdown is visible"
        )
        setDisplay(.locked(mode: mode, seconds: session.secondsRemaining(at: time), holdProgress: 0))
    }

    private func filter(_ event: KeyboardInput) -> Bool {
        let time = now
        switch phase {
        case .locked(var session):
            session.receive(event, at: time)
            phase = .locked(session)
            return true
        case .draining(var filter):
            let suppress = filter.suppresses(event, at: time, shortcutReleased: CleaningShortcut.isReleased)
            phase = .draining(filter)
            return suppress
        case .idle, .preparing:
            return false
        }
    }

    private func beginRelease(of session: CleaningSession, endingByShortcut: Bool = false) {
        releasePointer()
        endDisplayActivity()
        let time = now
        let filter = session.releaseFilter(at: time, endingByShortcut: endingByShortcut)
        if blocker.isActive && !filter.isFinished(at: time) {
            phase = .draining(filter)
            setDisplay(.ready)
        } else {
            reset()
        }
        hideWindow?()
    }

    private func interrupt(_ notice: Notice) {
        reset()
        showNotice(notice)
    }

    private func reset() {
        releasePointer()
        blocker.stop()
        endDisplayActivity()
        phase = .idle
        setDisplay(.ready)
        rearmShortcut()
    }

    private func rearmShortcut() {
        // A fully released chord is required even if the short release filter has expired.
        guard CleaningShortcut.isReleased else {
            ensureTimer()
            return
        }
        let registered = hotKey.register()
        if shortcutAvailable != registered { shortcutAvailable = registered }
        stopTimer()
    }

    private func setDisplay(_ value: Display) {
        if display != value { display = value }
    }

    private func ensureTimer() {
        guard timer == nil else { return }
        let timer = Timer(timeInterval: 0.05, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        self.timer = timer
        RunLoop.main.add(timer, forMode: .common)
    }

    private func stopTimer() {
        timer?.invalidate()
        timer = nil
    }

    private func endDisplayActivity() {
        if let keepDisplayAwake {
            ProcessInfo.processInfo.endActivity(keepDisplayAwake)
            self.keepDisplayAwake = nil
        }
    }

    private func activateForPointerLock() {
        if #available(macOS 14, *) {
            NSApp.activate()
        } else {
            NSApp.activate(ignoringOtherApps: true)
        }
    }

    private func releasePointer() {
        blocker.suppressPointer = false
        if cursorIsFrozen {
            _ = CGAssociateMouseAndMouseCursorPosition(1)
            cursorIsFrozen = false
        }
    }
}
