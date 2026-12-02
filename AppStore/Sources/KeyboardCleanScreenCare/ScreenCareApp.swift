import AppKit
import Combine
import KeyboardCleanCore
import SwiftUI

@main
@MainActor
struct KeyboardCleanScreenCareApp {
    static func main() {
        let app = NSApplication.shared
        let delegate = ScreenCareAppDelegate()
        app.setActivationPolicy(.regular)
        app.delegate = delegate
        withExtendedLifetime(delegate) { app.run() }
    }
}

@MainActor
private final class ScreenCareAppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate, NSWindowDelegate {
    private let controller = ScreenCareController()
    private let statusMenu = NSMenu()
    private var statusItem: NSStatusItem?
    private var mainWindow: ScreenCarePanel?
    private var overlayWindows: [NSWindow] = []
    private var workspaceObservers: [NSObjectProtocol] = []
    private var appObservers: [NSObjectProtocol] = []
    private var subscriptions = Set<AnyCancellable>()

    private lazy var toggleItem = menuItem("Start Screen Cleaning", action: #selector(toggleCleaningFromMenu))
    private lazy var openItem = menuItem("Open Screen Care", action: #selector(openMainWindow))
    private lazy var settingsItem = menuItem("Settings…", action: #selector(openSettingsFromMenu))
    private lazy var quitItem = menuItem("Quit KeyboardClean Screen Care", action: #selector(quitApp))

    func applicationDidFinishLaunching(_ notification: Notification) {
        controller.onStartOverlay = { [weak self] displayIDs in
            self?.presentOverlays(for: displayIDs) ?? false
        }
        controller.onEndOverlay = { [weak self] reopenControlWindow in
            self?.dismissOverlays(reopenControlWindow: reopenControlWindow)
        }

        installMainMenu()
        installStatusMenu()
        observeSystemEvents()
        showMainWindow()
    }

    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        if !controller.isCleaning {
            showMainWindow()
        }
        return false
    }

    func applicationWillTerminate(_ notification: Notification) {
        controller.endCleaning(completed: false, reopenControlWindow: false)
        workspaceObservers.forEach { NSWorkspace.shared.notificationCenter.removeObserver($0) }
        appObservers.forEach { NotificationCenter.default.removeObserver($0) }
        if let statusItem {
            NSStatusBar.system.removeStatusItem(statusItem)
        }
    }

    func applicationDidResignActive(_ notification: Notification) {
        controller.handleApplicationDidResignActive()
    }

    // MARK: - Menus

    private func installMainMenu() {
        let mainMenu = NSMenu()
        let appMenuItem = NSMenuItem()
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "Quit KeyboardClean Screen Care", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appMenuItem.submenu = appMenu
        mainMenu.addItem(appMenuItem)

        let windowMenuItem = NSMenuItem()
        let windowMenu = NSMenu(title: "Window")
        windowMenu.addItem(withTitle: "Close Window", action: #selector(closeMainWindow), keyEquivalent: "w")
        windowMenuItem.submenu = windowMenu
        mainMenu.addItem(windowMenuItem)

        NSApp.mainMenu = mainMenu
    }

    private func installStatusMenu() {
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        statusItem = item
        statusMenu.delegate = self
        statusMenu.autoenablesItems = false
        statusMenu.addItem(openItem)
        statusMenu.addItem(toggleItem)
        statusMenu.addItem(.separator())
        statusMenu.addItem(settingsItem)
        statusMenu.addItem(.separator())
        statusMenu.addItem(quitItem)
        item.menu = statusMenu

        controller.$activeSession
            .map { $0 != nil }
            .removeDuplicates()
            .sink { [weak self] cleaning in
                self?.updateStatusIcon(cleaning: cleaning)
            }
            .store(in: &subscriptions)
    }

    private func updateStatusIcon(cleaning: Bool) {
        let zh = controller.isChinese
        let label = cleaning
            ? (zh ? "擦键盘 · 屏幕清洁中" : "KeyboardClean Screen Care — Cleaning Active")
            : (zh ? "擦键盘 · 屏幕清洁" : "KeyboardClean Screen Care")
        let image = MenuBarIcon.makeImage(locked: cleaning, accessibilityDescription: label)
        statusItem?.button?.image = image
        statusItem?.button?.toolTip = label
        statusItem?.button?.setAccessibilityLabel(label)
    }

    private func menuItem(_ title: String, action: Selector) -> NSMenuItem {
        let item = NSMenuItem(title: title, action: action, keyEquivalent: "")
        item.target = self
        return item
    }

    func menuWillOpen(_ menu: NSMenu) {
        let zh = controller.isChinese
        openItem.title = zh ? "打开屏幕清洁" : "Open Screen Care"
        toggleItem.title = controller.isCleaning
            ? (zh ? "结束屏幕清洁" : "End Screen Cleaning")
            : (zh ? "开始屏幕清洁" : "Start Screen Cleaning")
        settingsItem.title = zh ? "设置…" : "Settings…"
        settingsItem.isEnabled = !controller.isCleaning
        quitItem.title = zh ? "退出 擦键盘 · 屏幕清洁" : "Quit KeyboardClean Screen Care"
    }

    // MARK: - Main Control Window

    private func ensureMainWindow() -> ScreenCarePanel {
        if let mainWindow { return mainWindow }
        let window = ScreenCarePanel(
            contentRect: NSRect(origin: .zero, size: ScreenCareControlView.size),
            styleMask: [.borderless],
            backing: .buffered,
            defer: false
        )
        window.title = "KeyboardClean Screen Care"
        window.isOpaque = false
        window.backgroundColor = .clear
        window.hasShadow = true
        window.isReleasedWhenClosed = false
        window.isRestorable = false
        window.isMovableByWindowBackground = true
        window.level = .normal
        window.collectionBehavior = [.moveToActiveSpace]
        window.onEscape = { [weak self] in
            guard let self else { return }
            if self.controller.isShowingSettings {
                self.controller.isShowingSettings = false
            } else {
                self.closeMainWindow()
            }
        }

        let host = NSHostingView(
            rootView: ScreenCareControlView(controller: controller) { [weak self] in
                self?.closeMainWindow()
            }
        )
        host.frame = NSRect(origin: .zero, size: ScreenCareControlView.size)
        host.wantsLayer = true
        host.layer?.backgroundColor = NSColor.clear.cgColor
        window.contentView = WindowGlassContainer.make(
            wrapping: host,
            size: ScreenCareControlView.size,
            cornerRadius: ScreenCareControlView.cornerRadius
        )
        window.delegate = self
        mainWindow = window
        return window
    }

    private func showMainWindow() {
        let window = ensureMainWindow()
        if !window.isVisible {
            let pointer = NSEvent.mouseLocation
            if let screen = NSScreen.screens.first(where: { $0.frame.contains(pointer) }) ?? NSScreen.main {
                let frame = screen.visibleFrame
                window.setFrameOrigin(
                    NSPoint(
                        x: frame.midX - window.frame.width * 0.5,
                        y: frame.midY - window.frame.height * 0.5
                    )
                )
            }
        }
        NSApp.activate()
        window.makeKeyAndOrderFront(nil)
    }

    @objc private func closeMainWindow() {
        mainWindow?.orderOut(nil)
    }

    func windowShouldClose(_ sender: NSWindow) -> Bool {
        sender.orderOut(nil)
        return false
    }

    // MARK: - Full-Screen Cleaning Overlays

    private func presentOverlays(for displayIDs: [UInt32]) -> Bool {
        let presentationGeneration = controller.sessionGeneration
        func isPresentationStillCurrent() -> Bool {
            controller.isCleaning && controller.sessionGeneration == presentationGeneration
        }

        guard let targetScreens = matchOverlayScreens(
            for: displayIDs,
            in: NSScreen.screens.map { (id: ScreenCareController.screenDisplayID($0), screen: $0) }
        ), isPresentationStillCurrent() else {
            return false
        }

        dismissOverlays(reopenControlWindow: false)
        guard isPresentationStillCurrent() else { return false }
        mainWindow?.orderOut(nil)
        guard isPresentationStillCurrent() else {
            return false
        }

        let mainDisplayID = NSScreen.main.flatMap { ScreenCareController.screenDisplayID($0) }
        let hudScreen = targetScreens.first(where: { $0 == NSScreen.main })
            ?? targetScreens.first(where: { mainDisplayID != nil && ScreenCareController.screenDisplayID($0) == mainDisplayID })
            ?? targetScreens.first

        // Cover menu bar & Dock cleanly while staying below Force Quit / system screen lock.
        let overlayLevel = NSWindow.Level(rawValue: Int(CGWindowLevelForKey(.mainMenuWindow)) + 1)

        var createdWindows: [NSWindow] = []
        var keyCandidate: NSWindow?
        for screen in targetScreens {
            let showsHUD = (screen == hudScreen)
            let window = ScreenCareOverlayWindow(
                contentRect: screen.frame,
                styleMask: [.borderless],
                backing: .buffered,
                defer: false
            )
            window.setFrame(screen.frame, display: true)
            window.isOpaque = true
            window.backgroundColor = .black
            window.hasShadow = false
            window.isReleasedWhenClosed = false
            window.isRestorable = false
            window.hidesOnDeactivate = true
            window.level = overlayLevel
            window.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary]
            window.onEscape = { [weak self] in
                guard let controller = self?.controller, controller.sessionGeneration == presentationGeneration else { return }
                controller.endCleaning(completed: false)
            }
            let host = NSHostingView(
                rootView: ScreenCareOverlayView(controller: controller, showsHUD: showsHUD)
            )
            host.frame = NSRect(origin: .zero, size: screen.frame.size)
            window.contentView = host
            createdWindows.append(window)
            if showsHUD {
                keyCandidate = window
            }
        }

        guard isPresentationStillCurrent() else {
            tearDownOverlayWindows(createdWindows)
            return false
        }

        overlayWindows = createdWindows

        NSApp.activate()
        guard isPresentationStillCurrent() else {
            tearDownOverlayWindows(createdWindows)
            return false
        }

        for window in createdWindows where window !== keyCandidate {
            guard isPresentationStillCurrent() else {
                tearDownOverlayWindows(createdWindows)
                return false
            }
            window.orderFrontRegardless()
        }

        guard isPresentationStillCurrent() else {
            tearDownOverlayWindows(createdWindows)
            return false
        }
        keyCandidate?.makeKeyAndOrderFront(nil)

        guard isPresentationStillCurrent() else {
            tearDownOverlayWindows(createdWindows)
            return false
        }
        return true
    }

    private func tearDownOverlayWindows(_ windows: [NSWindow]) {
        overlayWindows.removeAll { existing in
            windows.contains { $0 === existing }
        }
        for window in windows {
            window.orderOut(nil)
            window.contentView = nil
        }
    }

    private func dismissOverlays(reopenControlWindow: Bool = true) {
        let windows = overlayWindows
        overlayWindows.removeAll()
        for window in windows {
            window.orderOut(nil)
            window.contentView = nil
        }
        if reopenControlWindow && !controller.isCleaning {
            showMainWindow()
        }
    }

    // MARK: - Public Workspace & Display Observers

    private func observeSystemEvents() {
        let workspace = NSWorkspace.shared.notificationCenter
        let names: [Notification.Name] = [
            NSWorkspace.willSleepNotification,
            NSWorkspace.screensDidSleepNotification,
            NSWorkspace.sessionDidResignActiveNotification
        ]
        for name in names {
            workspaceObservers.append(
                workspace.addObserver(forName: name, object: nil, queue: .main) { [weak self] _ in
                    MainActor.assumeIsolated { self?.controller.handleSystemSessionChange() }
                }
            )
        }

        appObservers.append(
            NotificationCenter.default.addObserver(
                forName: NSApplication.didChangeScreenParametersNotification,
                object: nil,
                queue: .main
            ) { [weak self] _ in
                MainActor.assumeIsolated { self?.controller.refreshDisplays(geometryChanged: true) }
            }
        )
    }

    // MARK: - Menu Actions

    @objc private func openMainWindow() {
        if controller.isCleaning {
            controller.setControlsVisible(true)
            NSApp.activate()
            return
        }
        controller.isShowingSettings = false
        showMainWindow()
    }

    @objc private func openSettingsFromMenu() {
        guard !controller.isCleaning else { return }
        controller.refreshLoginStatus()
        controller.isShowingSettings = true
        showMainWindow()
    }

    @objc private func toggleCleaningFromMenu() {
        if controller.isCleaning {
            controller.endCleaning(completed: false)
        } else {
            controller.startCleaning()
        }
    }

    @objc private func quitApp() {
        NSApp.terminate(nil)
    }
}

/// Matches each unique requested display ID 1-to-1 against live screens,
/// deduplicating mirrored/duplicate entries and failing if any requested ID is missing.
func matchOverlayScreens<Screen>(
    for requestedDisplayIDs: [UInt32],
    in liveScreens: [(id: UInt32?, screen: Screen)]
) -> [Screen]? {
    var uniqueRequestedIDs: [UInt32] = []
    var seenRequested = Set<UInt32>()
    for id in requestedDisplayIDs {
        if seenRequested.insert(id).inserted {
            uniqueRequestedIDs.append(id)
        }
    }
    guard !uniqueRequestedIDs.isEmpty else { return nil }

    var liveByID: [UInt32: Screen] = [:]
    for entry in liveScreens {
        guard let id = entry.id else { continue }
        if liveByID[id] == nil {
            liveByID[id] = entry.screen
        }
    }

    var matched: [Screen] = []
    matched.reserveCapacity(uniqueRequestedIDs.count)
    for id in uniqueRequestedIDs {
        guard let screen = liveByID[id] else {
            return nil
        }
        matched.append(screen)
    }
    return matched
}

private final class ScreenCarePanel: NSPanel {
    var onEscape: (() -> Void)?

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }

    override func cancelOperation(_ sender: Any?) {
        onEscape?()
    }
}

private final class ScreenCareOverlayWindow: NSWindow {
    var onEscape: (() -> Void)?

    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { true }

    override func cancelOperation(_ sender: Any?) {
        onEscape?()
    }
}
