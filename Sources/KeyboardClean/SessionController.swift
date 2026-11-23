import AppKit
import Combine
import CoreGraphics

@MainActor
final class SessionController: ObservableObject {
    enum Display: Equatable {
        case ready
        case preparing
        case locked(seconds: Int, holdProgress: Double)
    }

    enum Notice: Equatable {
        case accessRequired
        case tapUnavailable
        case secureInput
        case releaseKeys
        case interrupted
        case login(String)

        var message: String {
            switch self {
            case .accessRequired:
                return "Allow KeyboardClean in Privacy & Security › Accessibility, then check again."
            case .tapUnavailable:
                return "macOS didn’t allow the keyboard lock. Check Accessibility and Input Monitoring, then reopen KeyboardClean."
            case .secureInput:
                return "Secure Keyboard Entry is active. Leave the password field or close the app using secure input, then try again."
            case .releaseKeys:
                return "Release K and the modifier keys before starting a cleaning session."
            case .interrupted:
                return "The keyboard lock stopped. Your keyboard is available."
            case .login(let message):
                return message
            }
        }
    }

    private enum Phase {
        case idle
        case preparing(until: TimeInterval)
        case locked(CleaningSession)
        case draining(KeyboardReleaseFilter)
    }

    @Published private(set) var display: Display = .ready
    @Published private(set) var notice: Notice?
    @Published private(set) var shortcutAvailable = true

    var showWindow: (() -> Void)?
    var hideWindow: (() -> Void)?

    private let blocker = KeyboardBlocker()
    private let hotKey = HotKeyManager()
    private var phase: Phase = .idle
    private var timer: Timer?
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
        hotKey.onPress = { [weak self] in self?.startCleaning() }
        blocker.shouldSuppress = { [weak self] input in self?.filter(input) ?? false }
    }

    func beginStandby() {
        rearmShortcut()
        if !InputAccess.canControlInput {
            notice = .accessRequired
            showWindow?()
        }
    }

    func startCleaning() {
        guard canStart else { return }
        notice = nil
        guard InputAccess.canControlInput else {
            showNotice(.accessRequired)
            return
        }
        guard !InputAccess.secureInputIsOn else {
            showNotice(.secureInput)
            return
        }

        // Keep the Carbon registration until the press that started this request is released.
        phase = .preparing(until: now + 3)
        setDisplay(.preparing)
        showWindow?()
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

    func checkPermissionAgain() {
        if !InputAccess.canControlInput {
            notice = .accessRequired
        } else if notice == .accessRequired || notice == .tapUnavailable {
            notice = nil
        }
        if canStart { rearmShortcut() }
    }

    func showNotice(_ notice: Notice) {
        self.notice = notice
        showWindow?()
    }

    func stop() {
        blocker.stop()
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
        case .preparing(let deadline):
            if CleaningShortcut.canStartLock {
                startBlocking(at: time)
            } else if time >= deadline {
                reset()
                showNotice(.releaseKeys)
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
                setDisplay(.locked(seconds: session.secondsRemaining(at: time),
                                   holdProgress: session.holdProgress(at: time)))
            }
        case .draining(let filter):
            if filter.isFinished(at: time, shortcutReleased: CleaningShortcut.isReleased)
                || !blocker.isActive { reset() }
        }
    }

    private func startBlocking(at time: TimeInterval) {
        hotKey.unregister()
        guard !InputAccess.secureInputIsOn else {
            interrupt(.secureInput)
            return
        }
        let session = CleaningSession(startedAt: time)
        guard blocker.start() else {
            interrupt(InputAccess.canControlInput ? .tapUnavailable : .accessRequired)
            return
        }
        phase = .locked(session)
        nextHealthCheck = time
        setDisplay(.locked(seconds: session.secondsRemaining(at: time), holdProgress: 0))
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
        blocker.stop()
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
}
