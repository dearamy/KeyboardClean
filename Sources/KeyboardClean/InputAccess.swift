import AppKit
import ApplicationServices
import Carbon.HIToolbox

enum InputAccess {
    static var canControlInput: Bool {
        AXIsProcessTrusted() || CGPreflightPostEventAccess()
    }

    static var secureInputIsOn: Bool {
        IsSecureEventInputEnabled()
    }

    static func requestControlAccess() {
        guard !canControlInput else { return }
        if #available(macOS 27, *) {
            _ = CGRequestPostEventAccess()
        } else {
            let options = [kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true]
            _ = AXIsProcessTrustedWithOptions(options as CFDictionary)
        }
    }

    static func openAccessibilitySettings() {
        requestControlAccess()
        openPrivacyPane("Privacy_Accessibility")
    }

    static func openInputMonitoringSettings() {
        if !CGPreflightListenEventAccess() { _ = CGRequestListenEventAccess() }
        openPrivacyPane("Privacy_ListenEvent")
    }

    static func revealApp() {
        NSWorkspace.shared.activateFileViewerSelecting([Bundle.main.bundleURL])
    }

    private static func openPrivacyPane(_ name: String) {
        if let pane = URL(string: "x-apple.systempreferences:com.apple.preference.security?\(name)"),
           NSWorkspace.shared.open(pane) { return }
        if let settings = NSWorkspace.shared.urlForApplication(withBundleIdentifier: "com.apple.systempreferences") {
            NSWorkspace.shared.open(settings)
        }
    }
}
