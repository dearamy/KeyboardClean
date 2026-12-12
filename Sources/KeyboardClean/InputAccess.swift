import AppKit
import ApplicationServices
import Carbon.HIToolbox

enum InputAccess {
    enum TapDragIssue: Equatable {
        case systemDragging, tapToClickOff, access
    }

    static var tapDragIssue: TapDragIssue? {
        let trackpad = UserDefaults(suiteName: "com.apple.AppleMultitouchTrackpad")
        if trackpad?.bool(forKey: "Dragging") == true || trackpad?.bool(forKey: "DragLock") == true {
            return .systemDragging
        }
        if trackpad?.object(forKey: "Clicking") as? Bool == false { return .tapToClickOff }
        return nil
    }

    static func openTrackpadSettings(dragging: Bool) {
        let pane = dragging ? "com.apple.Accessibility-Settings.extension?Mouse" : "com.apple.Trackpad-Settings.extension"
        if let url = URL(string: "x-apple.systempreferences:\(pane)") {
            NSWorkspace.shared.open(url)
        }
    }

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
