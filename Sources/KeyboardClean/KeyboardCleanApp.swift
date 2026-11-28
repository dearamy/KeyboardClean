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
    private var subscriptions = Set<AnyCancellable>()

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
        controller.$display.map { display in
            if case .locked = display { return true }
            return false
        }
        .removeDuplicates()
        .sink { [weak self] locked in self?.updateStatusIcon(locked: locked) }
        .store(in: &subscriptions)

        controller.$display
            .map(WindowPresentation.forDisplay)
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
        let initialPresentation = WindowPresentation.forDisplay(controller.display)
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
        let presentation: WindowPresentation = (token != nil)
            ? .cleaningHUD
            : WindowPresentation.forDisplay(controller.display)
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

    static func forDisplay(_ display: SessionController.Display) -> WindowPresentation {
        switch display {
        case .ready: return .normal
        case .preparing, .locked: return .cleaningHUD
        }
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

/// Native macOS window container: real `NSGlassEffectView` on macOS 26+ with a crisp rounded `NSVisualEffectView` fallback on macOS 13–15.
@MainActor
enum WindowGlassContainer {
    static func make(wrapping contentView: NSView, size: CGSize, cornerRadius: CGFloat) -> NSView {
        contentView.frame = NSRect(origin: .zero, size: size)
        contentView.autoresizingMask = [.width, .height]

#if compiler(>=6.2)
        if #available(macOS 26.0, *) {
            let glass = NSGlassEffectView(frame: NSRect(origin: .zero, size: size))
            glass.style = .regular
            glass.cornerRadius = cornerRadius
            glass.contentView = contentView
            return glass
        }
#endif

        let effect = NSVisualEffectView(frame: NSRect(origin: .zero, size: size))
        effect.blendingMode = .behindWindow
        effect.material = .popover
        effect.state = .active
        effect.maskImage = makeRoundedMaskImage(size: size, cornerRadius: cornerRadius)
        effect.addSubview(contentView)
        return effect
    }

    static func makeRoundedMaskImage(size: CGSize, cornerRadius: CGFloat) -> NSImage {
        let safeSize = NSSize(width: max(2, size.width), height: max(2, size.height))
        let bounds = NSRect(origin: .zero, size: safeSize)
        let clampedRadius = min(max(0, cornerRadius), min(safeSize.width, safeSize.height) * 0.5)
        let image = NSImage(size: safeSize, flipped: false) { _ in
            NSColor.clear.setFill()
            bounds.fill()
            NSColor.black.setFill()
            NSBezierPath(roundedRect: bounds, xRadius: clampedRadius, yRadius: clampedRadius).fill()
            return true
        }
        image.isTemplate = false
        return image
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
