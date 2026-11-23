import AppKit
import Combine
import ServiceManagement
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
    private var panel: NSPanel?
    private var workspaceObservers: [NSObjectProtocol] = []
    private var screenLockObserver: NSObjectProtocol?
    private var subscription: AnyCancellable?

    private lazy var toggleItem = menuItem("Start Cleaning", action: #selector(startFromMenu))
    private let modeMenu = NSMenu(title: "Default Cleaning Mode")
    private lazy var modeItem = NSMenuItem(title: modeMenu.title, action: nil, keyEquivalent: "")
    private lazy var loginItem = menuItem("Launch at Login", action: #selector(toggleLogin))
    private lazy var loginSettingsItem = menuItem("Open Login Items Settings", action: #selector(openLoginSettings))

    func applicationDidFinishLaunching(_ notification: Notification) {
        controller.showWindow = { [weak self] in self?.showPanel() }
        controller.hideWindow = { [weak self] in self?.panel?.orderOut(nil) }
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
        for mode in CleaningMode.allCases {
            let item = menuItem(mode.title, action: #selector(selectModeFromMenu(_:)))
            item.representedObject = mode
            modeMenu.addItem(item)
        }
        modeItem.submenu = modeMenu
        statusMenu.addItem(modeItem)
        statusMenu.addItem(.separator())
        statusMenu.addItem(loginItem)
        statusMenu.addItem(loginSettingsItem)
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
        case .ready: toggleItem.title = "Clean \(controller.mode.title)"
        case .preparing: toggleItem.title = "Cancel"
        case .locked: toggleItem.title = "End Cleaning Mode"
        }
        toggleItem.action = controller.canEnd ? #selector(endFromMenu) : #selector(startFromMenu)
        toggleItem.isEnabled = controller.canStart || controller.canEnd
        modeItem.isEnabled = controller.canStart
        for item in modeMenu.items {
            item.state = item.representedObject as? CleaningMode == controller.mode ? .on : .off
        }

        let status = SMAppService.mainApp.status
        loginItem.state = status == .enabled || status == .requiresApproval ? .on : .off
        loginSettingsItem.isHidden = status != .requiresApproval
    }

    private func showPanel() {
        if panel == nil {
            let panel = NSPanel(contentRect: NSRect(origin: .zero, size: CleaningView.size),
                                styleMask: [.titled, .closable, .nonactivatingPanel, .fullSizeContentView],
                                backing: .buffered, defer: false)
            panel.title = "KeyboardClean"
            panel.titleVisibility = .hidden
            panel.titlebarAppearsTransparent = true
            panel.isReleasedWhenClosed = false
            panel.isRestorable = false
            panel.isMovableByWindowBackground = true
            panel.hidesOnDeactivate = false
            panel.isFloatingPanel = true
            panel.level = .floating
            panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]
            panel.contentView = ClickThroughHost(rootView: CleaningView(controller: controller))
            panel.delegate = self
            self.panel = panel
        }

        guard let panel else { return }
        if !panel.isVisible {
            let pointer = NSEvent.mouseLocation
            if let screen = NSScreen.screens.first(where: { $0.frame.contains(pointer) }) ?? NSScreen.main {
                let frame = screen.visibleFrame
                panel.setFrameOrigin(NSPoint(x: frame.midX - panel.frame.width / 2,
                                             y: frame.midY - panel.frame.height / 2))
            }
        }
        panel.orderFrontRegardless()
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
        showPanel()
    }

    @objc private func startFromMenu() {
        controller.startCleaning()
    }

    @objc private func endFromMenu() {
        controller.endFromWindow()
    }

    @objc private func selectModeFromMenu(_ sender: NSMenuItem) {
        if let mode = sender.representedObject as? CleaningMode {
            controller.selectMode(mode)
        }
    }

    @objc private func toggleLogin() {
        let service = SMAppService.mainApp
        do {
            if service.status == .enabled || service.status == .requiresApproval {
                try service.unregister()
            } else {
                try service.register()
                if service.status == .requiresApproval {
                    controller.showNotice(.login("Allow KeyboardClean in System Settings › General › Login Items."))
                }
            }
        } catch {
            controller.showNotice(.login("The login setting couldn’t be changed. Move KeyboardClean to Applications and try again."))
        }
    }

    @objc private func openLoginSettings() {
        SMAppService.openSystemSettingsLoginItems()
    }

    @objc private func quit() {
        NSApp.terminate(nil)
    }
}

private final class ClickThroughHost<Content: View>: NSHostingView<Content> {
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
}
