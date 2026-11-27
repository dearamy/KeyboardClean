import AppKit
import Combine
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
    private var screenLockObserver: NSObjectProtocol?
    private var subscription: AnyCancellable?

    private lazy var toggleItem = menuItem("Start Cleaning", action: #selector(startFromMenu))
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
        if let screenLockObserver { DistributedNotificationCenter.default().removeObserver(screenLockObserver) }
        if let statusItem { NSStatusBar.system.removeStatusItem(statusItem) }
    }

    func applicationWillResignActive(_ notification: Notification) {
        if controller.isRecordingShortcut {
            controller.cancelShortcutRecording()
        }
        controller.endOnDeactivation()
    }

    private func installStatusMenu() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        statusItem = item
        statusMenu.delegate = self
        statusMenu.autoenablesItems = false
        statusMenu.addItem(menuItem("Open KeyboardClean", action: #selector(openPanel)))
        statusMenu.addItem(toggleItem)
        statusMenu.addItem(.separator())
        statusMenu.addItem(settingsItem)
        statusMenu.addItem(.separator())
        statusMenu.addItem(menuItem("Quit KeyboardClean", action: #selector(quit)))
        item.menu = statusMenu
        subscription = controller.$display.map { display in
            if case .locked = display { return true }
            return false
        }
        .removeDuplicates()
        .sink { [weak self] locked in self?.updateStatusIcon(locked: locked) }
    }

    private func menuItem(_ title: String, action: Selector) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: action, keyEquivalent: "")
        item.target = self
        return item
    }

    private func updateStatusIcon(locked: Bool) {
        let label = locked ? "KeyboardClean — Cleaning Mode Active" : "KeyboardClean"
        let image = NSImage(systemSymbolName: locked ? "lock.fill" : "keyboard",
                            accessibilityDescription: label)
        image?.isTemplate = true
        statusItem?.button?.image = image
        statusItem?.button?.toolTip = label
        statusItem?.button?.setAccessibilityLabel(label)
    }

    func menuWillOpen(_ menu: NSMenu) {
        switch controller.display {
        case .ready: toggleItem.title = "Start Cleaning (\(controller.targets.title))"
        case .preparing: toggleItem.title = "Cancel"
        case .locked: toggleItem.title = "End Cleaning Mode"
        }
        toggleItem.action = controller.canEnd ? #selector(endFromMenu) : #selector(startFromMenu)
        toggleItem.isEnabled = controller.canStart || controller.canEnd
        settingsItem.isEnabled = controller.canStart
    }

    private func ensurePanel() -> LiquidGlassPanel {
        if let panel { return panel }
        let panel = LiquidGlassPanel(
            contentRect: NSRect(origin: .zero, size: CleaningView.size),
            styleMask: [.borderless, .nonactivatingPanel],
            backing: .buffered,
            defer: false
        )
        panel.title = "KeyboardClean"
        panel.isOpaque = false
        panel.backgroundColor = .clear
        panel.hasShadow = false
        panel.isReleasedWhenClosed = false
        panel.isRestorable = false
        panel.isMovableByWindowBackground = true
        panel.hidesOnDeactivate = false
        panel.isFloatingPanel = true
        panel.level = .floating
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]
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
        host.wantsLayer = true
        host.layer?.backgroundColor = NSColor.clear.cgColor
        panel.contentView = host
        panel.delegate = self
        self.panel = panel
        return panel
    }

    private func showPanel(confirmingSession token: UInt64? = nil) {
        let panel = ensurePanel()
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
        panel.orderFrontRegardless()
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
        if #available(macOS 14, *) {
            NSApp.activate()
        } else {
            NSApp.activate(ignoringOtherApps: true)
        }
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
        for name in [NSWorkspace.willSleepNotification, NSWorkspace.screensDidSleepNotification,
                     NSWorkspace.sessionDidResignActiveNotification] {
            workspaceObservers.append(workspace.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.controller.endForSessionChange() }
            })
        }
        screenLockObserver = DistributedNotificationCenter.default()
            .addObserver(forName: Notification.Name("com.apple.screenIsLocked"), object: nil, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated { self?.controller.endForSessionChange() }
            }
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

/// Borderless floating optical Liquid Glass panel that can still become key for custom shortcut recording and Escape handling.
private final class LiquidGlassPanel: NSPanel {
    var onEscape: (() -> Void)?

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }

    override func cancelOperation(_ sender: Any?) {
        onEscape?()
    }
}

private final class ClickThroughHost<Content: View>: NSHostingView<Content> {
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
}
