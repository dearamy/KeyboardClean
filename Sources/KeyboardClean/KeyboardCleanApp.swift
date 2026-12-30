import AppKit
import Combine
import KeyboardCleanCore
import SwiftUI

@main
@MainActor
struct KeyboardCleanApp {
    static func main() {
        let app = NSApplication.shared
        let delegate = AppDelegate()
        app.setActivationPolicy(.accessory)
        app.delegate = delegate
        withExtendedLifetime(delegate) { app.run() }
    }
}

@MainActor
private final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate, NSWindowDelegate {
    private let controller = SessionController()
    private let statusMenu = NSMenu()
    private var statusItem: NSStatusItem?
    private var panel: LiquidGlassPanel?
    private var workspaceObservers: [NSObjectProtocol] = []
    private var screenLockObservers: [NSObjectProtocol] = []
    private var subscriptions = Set<AnyCancellable>()

    private lazy var toggleItem = menuItem("Start Cleaning", action: #selector(startFromMenu))
    private lazy var middleClickItem = menuItem("Three-Finger Middle Click", action: #selector(toggleMiddleClick))
    private lazy var tapDragItem = menuItem("Double-Tap Drag", action: #selector(toggleTapDrag))
    private lazy var settingsItem = menuItem("Settings…", action: #selector(openSettingsFromMenu))

    func applicationDidFinishLaunching(_ notification: Notification) {
        controller.showWindow = { [weak self] in self?.showPanel() }
        controller.showWindowForSession = { [weak self] token in self?.showPanel(confirmingSession: token) }
        controller.hideWindow = { [weak self] in self?.panel?.orderOut(nil) }
        controller.focusWindowForRecording = { [weak self] in self?.focusPanelForRecording() }
        controller.isHudVisibleForLock = { [weak self] in
            guard let panel = self?.panel else { return false }
            return panel.isVisible && panel.isOnActiveSpace && panel.occlusionState.contains(.visible)
        }
        installStatusMenu()
        observeSessionChanges()
        controller.beginStandby()
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        showPanel()
        return false
    }

    func applicationWillTerminate(_ notification: Notification) {
        controller.stop()
        workspaceObservers.forEach { NSWorkspace.shared.notificationCenter.removeObserver($0) }
        screenLockObservers.forEach { DistributedNotificationCenter.default().removeObserver($0) }
        if let statusItem { NSStatusBar.system.removeStatusItem(statusItem) }
    }

    func applicationWillResignActive(_ notification: Notification) {
        if controller.isRecordingShortcut {
            controller.cancelShortcutRecording()
        }
        controller.endOnDeactivation()
    }

    func applicationDidBecomeActive(_ notification: Notification) {
        if controller.isShowingSettings { controller.refreshTrackpad() }
    }

    private func installStatusMenu() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        statusItem = item
        statusMenu.delegate = self
        statusMenu.autoenablesItems = false
        statusMenu.addItem(menuItem("Open KeyboardClean", action: #selector(openPanel)))
        statusMenu.addItem(toggleItem)
        statusMenu.addItem(.separator())
        statusMenu.addItem(middleClickItem)
        statusMenu.addItem(tapDragItem)
        statusMenu.addItem(settingsItem)
        statusMenu.addItem(.separator())
        statusMenu.addItem(menuItem("Quit KeyboardClean", action: #selector(quit)))
        item.menu = statusMenu
        controller.$display.map { display -> LockTargets? in
            if case .locked(let targets, _, _, _, _) = display { return targets }
            return nil
        }
        .removeDuplicates()
        .sink { [weak self] targets in self?.updateStatusIcon(targets: targets) }
        .store(in: &subscriptions)

        controller.$display
            .map { [controller] display in
                WindowPresentation.forDisplay(display, preparingTargets: controller.activeTargets)
            }
            .removeDuplicates()
            .sink { [weak self] presentation in
                self?.applyWindowPresentation(presentation)
            }
            .store(in: &subscriptions)
    }

    private func menuItem(_ title: String, action: Selector) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: action, keyEquivalent: "")
        item.target = self
        return item
    }

    private func updateStatusIcon(targets: LockTargets?) {
        let label: String
        switch targets {
        case .some(let targets) where !targets.includesKeyboard:
            label = "KeyboardClean — Pointer Locked; Keyboard Active"
        case .some(let targets) where targets.includesPointer:
            label = "KeyboardClean — Keyboard & Pointer Locked"
        case .some:
            label = "KeyboardClean — Keyboard Locked"
        case .none:
            label = "KeyboardClean"
        }
        let image = MenuBarIcon.makeImage(locked: targets != nil, accessibilityDescription: label)
        statusItem?.button?.image = image
        // A stuck AppKit status-item tooltip can cover controls in other apps.
        statusItem?.button?.setAccessibilityLabel(label)
    }

    func menuWillOpen(_ menu: NSMenu) {
        if controller.canStart { controller.refreshTrackpad() }
        switch controller.display {
        case .ready: toggleItem.title = "Start Cleaning (\(controller.targets.title))"
        case .preparing: toggleItem.title = "Cancel"
        case .locked(let targets, _, _, _, _):
            toggleItem.title = targets.includesKeyboard ? "End Cleaning Mode" : "End Pointer Lock (Keyboard Active)"
        }
        toggleItem.action = controller.canEnd ? #selector(endFromMenu) : #selector(startFromMenu)
        toggleItem.isEnabled = controller.canStart || controller.canEnd
        middleClickItem.state = controller.threeFingerMiddleClick ? .on : .off
        middleClickItem.isEnabled = controller.canStart && !controller.isRecordingShortcut
        tapDragItem.state = controller.tapDragEnabled ? .on : .off
        tapDragItem.isEnabled = middleClickItem.isEnabled
        tapDragItem.title = controller.tapDragIssue == nil ? "Double-Tap Drag" : "Double-Tap Drag (Paused)"
        settingsItem.isEnabled = controller.canStart
    }

    private func ensurePanel() -> LiquidGlassPanel {
        if let panel { return panel }
        let panel = LiquidGlassPanel(
            contentRect: NSRect(origin: .zero, size: CleaningView.size),
            styleMask: [.borderless],
            backing: .buffered,
            defer: false
        )
        panel.title = "KeyboardClean"
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = true
        panel.isReleasedWhenClosed = false
        panel.isRestorable = false
        panel.isMovableByWindowBackground = true
        panel.hidesOnDeactivate = false
        let initialPresentation = WindowPresentation.forDisplay(controller.display, preparingTargets: controller.activeTargets)
        panel.allowsMainWindow = initialPresentation.canBecomeMain
        initialPresentation.apply(to: panel)
        panel.onEscape = { [weak self] in
            guard let self else { return }
            if self.controller.isRecordingShortcut {
                self.controller.cancelShortcutRecording()
            } else if self.controller.display == .ready && self.controller.isShowingSettings {
                self.controller.closeSettings()
            } else if self.controller.display == .ready || self.controller.display == .preparing {
                self.controller.endFromWindow()
            }
        }
        let host = ClickThroughHost(rootView: CleaningView(controller: controller))
        host.frame = NSRect(origin: .zero, size: CleaningView.size)
        host.wantsLayer = true
        host.layer?.backgroundColor = NSColor.clear.cgColor
        panel.contentView = WindowGlassContainer.make(
            wrapping: host,
            size: CleaningView.size,
            cornerRadius: CleaningView.cornerRadius
        )
        panel.delegate = self
        self.panel = panel
        return panel
    }

    private func applyWindowPresentation(_ presentation: WindowPresentation) {
        guard let panel else { return }
        panel.allowsMainWindow = presentation.canBecomeMain
        presentation.apply(to: panel)
    }

    private func activateApp() {
        if #available(macOS 14, *) {
            NSApp.activate()
        } else {
            NSApp.activate(ignoringOtherApps: true)
        }
    }

    private func showPanel(confirmingSession token: UInt64? = nil) {
        let panel = ensurePanel()
        let presentation = WindowPresentation.forDisplay(controller.display, preparingTargets: controller.activeTargets)
        panel.allowsMainWindow = presentation.canBecomeMain
        presentation.apply(to: panel)

        if panel.isVisible && !panel.isOnActiveSpace {
            panel.orderOut(nil)
        }
        if !panel.isVisible {
            let pointer = NSEvent.mouseLocation
            if let screen = NSScreen.screens.first(where: { $0.frame.contains(pointer) }) ?? NSScreen.main {
                let frame = screen.visibleFrame
                panel.setFrameOrigin(NSPoint(x: frame.midX - panel.frame.width / 2,
                                             y: frame.midY - panel.frame.height / 2))
            }
        }
        if presentation.activatesOnShow {
            activateApp()
            panel.makeKeyAndOrderFront(nil)
        } else {
            panel.orderFrontRegardless()
        }
        guard let token else { return }
        panel.displayIfNeeded()
        confirmPanelOnActiveSpace(panel, token: token, remainingRetries: 60)
    }

    private func confirmPanelOnActiveSpace(_ panel: NSPanel, token: UInt64, remainingRetries: Int) {
        DispatchQueue.main.async { [weak self, weak panel] in
            MainActor.assumeIsolated {
                guard let self, let panel, self.controller.display == .preparing else { return }
                if panel.isVisible && panel.isOnActiveSpace && panel.occlusionState.contains(.visible) {
                    self.controller.confirmHudVisible(for: token)
                } else if remainingRetries > 0 {
                    DispatchQueue.main.asyncAfter(deadline: .now() + .milliseconds(50)) { [weak self, weak panel] in
                        MainActor.assumeIsolated {
                            guard let self, let panel else { return }
                            self.confirmPanelOnActiveSpace(panel, token: token, remainingRetries: remainingRetries - 1)
                        }
                    }
                }
            }
        }
    }

    private func focusPanelForRecording() {
        let panel = ensurePanel()
        if !panel.isVisible { showPanel() }
        activateApp()
        panel.makeKeyAndOrderFront(nil)
    }

    func windowDidResignKey(_ notification: Notification) {
        if controller.isRecordingShortcut {
            controller.cancelShortcutRecording()
        }
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        controller.endFromWindow()
        return false
    }

    private func observeSessionChanges() {
        let workspace = NSWorkspace.shared.notificationCenter
        // The user may change native dragging or revoke access and then
        // return directly to Finder without ever activating our panel.
        workspaceObservers.append(workspace.addObserver(
            forName: NSWorkspace.didDeactivateApplicationNotification, object: nil, queue: .main
        ) { [weak self] note in
            let app = note.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication
            guard app?.bundleIdentifier == "com.apple.systempreferences" else { return }
            MainActor.assumeIsolated { self?.controller.refreshTrackpad() }
        })
        let changes: [(Notification.Name, Notification.Name, SessionController.Suspension)] = [
            (NSWorkspace.willSleepNotification, NSWorkspace.didWakeNotification, .sleep),
            (NSWorkspace.screensDidSleepNotification, NSWorkspace.screensDidWakeNotification, .displaySleep),
            (NSWorkspace.sessionDidResignActiveNotification, NSWorkspace.sessionDidBecomeActiveNotification, .userSwitch)
        ]
        for (pause, resume, reason) in changes {
            workspaceObservers.append(workspace.addObserver(forName: pause, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.controller.endForSessionChange(reason) }
            })
            workspaceObservers.append(workspace.addObserver(forName: resume, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.controller.resumeAfterSessionChange(reason) }
            })
        }
        let distributed = DistributedNotificationCenter.default()
        screenLockObservers.append(distributed.addObserver(
            forName: Notification.Name("com.apple.screenIsLocked"), object: nil, queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated { self?.controller.endForSessionChange(.screenLock) }
        })
        screenLockObservers.append(distributed.addObserver(
            forName: Notification.Name("com.apple.screenIsUnlocked"), object: nil, queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated { self?.controller.resumeAfterSessionChange(.screenLock) }
        })
    }

    @objc private func toggleMiddleClick() {
        controller.setMiddleClick(!controller.threeFingerMiddleClick)
        if controller.middleClickUnavailable { showTrackpadSettings() }
    }

    @objc private func toggleTapDrag() {
        controller.setTapDrag(!controller.tapDragEnabled)
        if controller.tapDragIssue != nil { showTrackpadSettings() }
    }

    private func showTrackpadSettings() {
        controller.showingTrackpadSettings = true
        controller.openSettings()
    }

    @objc private func openPanel() {
        controller.closeSettings()
        showPanel()
    }

    @objc private func openSettingsFromMenu() {
        controller.openSettings()
    }

    @objc private func startFromMenu() {
        controller.startCleaning()
    }

    @objc private func endFromMenu() {
        controller.endFromWindow()
    }

    @objc private func quit() {
        NSApp.terminate(nil)
    }
}

/// Window layering policy: normal non-floating window when idle, floating HUD only during active cleaning.
struct WindowPresentation: Equatable {
    let isFloating: Bool
    let level: NSWindow.Level
    let collectionBehavior: NSWindow.CollectionBehavior
    let isNonActivating: Bool
    let canBecomeMain: Bool
    let activatesOnShow: Bool

    static let normal = WindowPresentation(
        isFloating: false,
        level: .normal,
        collectionBehavior: [.moveToActiveSpace],
        isNonActivating: false,
        canBecomeMain: true,
        activatesOnShow: true
    )

    static let cleaningHUD = WindowPresentation(
        isFloating: true,
        level: .floating,
        collectionBehavior: [.canJoinAllSpaces, .fullScreenAuxiliary],
        isNonActivating: true,
        canBecomeMain: false,
        activatesOnShow: false
    )

    // Freezing the cursor requires foreground access. A nonactivating panel gives
    // that access away when entering preparation, so full locks must keep a key window.
    static let fullLockHUD = WindowPresentation(
        isFloating: true,
        level: .floating,
        collectionBehavior: [.canJoinAllSpaces, .fullScreenAuxiliary],
        isNonActivating: false,
        canBecomeMain: true,
        activatesOnShow: true
    )

    static func forDisplay(_ display: SessionController.Display,
                           preparingTargets: LockTargets? = nil) -> WindowPresentation {
        let targets: LockTargets?
        switch display {
        case .ready: return .normal
        case .preparing: targets = preparingTargets
        case .locked(let lockedTargets, _, _, _, _): targets = lockedTargets
        }
        return targets?.includesKeyboard == true && targets?.includesPointer == true ? .fullLockHUD : .cleaningHUD
    }

    @MainActor
    func apply(to panel: NSPanel) {
        if isNonActivating {
            if !panel.styleMask.contains(.nonactivatingPanel) {
                panel.styleMask.insert(.nonactivatingPanel)
            }
        } else if panel.styleMask.contains(.nonactivatingPanel) {
            panel.styleMask.remove(.nonactivatingPanel)
        }
        if panel.isFloatingPanel != isFloating {
            panel.isFloatingPanel = isFloating
        }
        if panel.level != level {
            panel.level = level
        }
        if panel.collectionBehavior != collectionBehavior {
            panel.collectionBehavior = collectionBehavior
        }
    }
}

/// Borderless native Liquid Glass panel: behaves as a normal window when idle and promotes to a floating HUD while cleaning.
private final class LiquidGlassPanel: NSPanel {
    var onEscape: (() -> Void)?
    var allowsMainWindow = true

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { allowsMainWindow }

    override func cancelOperation(_ sender: Any?) {
        onEscape?()
    }
}

private final class ClickThroughHost<Content: View>: NSHostingView<Content> {
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
}
