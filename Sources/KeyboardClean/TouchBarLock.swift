import AppKit
import TouchBarBridge

@MainActor
final class TouchBarLock {
    enum StartResult: Equatable {
        case noDisplay
        case presented
        case unavailable
    }

    private let hasDisplay: () -> Bool
    private let present: (NSTouchBar) -> Bool
    private let dismiss: (NSTouchBar) -> Bool
    private var bar: NSTouchBar?

    init(
        hasDisplay: @escaping () -> Bool = KCHasTouchBar,
        present: @escaping (NSTouchBar) -> Bool = KCPresentTouchBarLock,
        dismiss: @escaping (NSTouchBar) -> Bool = KCDismissTouchBarLock
    ) {
        self.hasDisplay = hasDisplay
        self.present = present
        self.dismiss = dismiss
    }

    var hasTouchBarDisplay: Bool { hasDisplay() }

    func start(beforePresent: () -> Bool = { true }) -> StartResult {
        guard stop() else { return .unavailable }
        guard hasDisplay() else { return .noDisplay }
        guard beforePresent() else { return .unavailable }

        let indicator = NSCustomTouchBarItem(identifier: .init("com.dearamy.KeyboardClean.touchbar.lock"))
        let label = NSTextField(labelWithString: "Touch Bar Locked")
        label.isSelectable = false
        indicator.view = label

        // The original Touch Bar has a software Escape key on the left.
        let escapeSpace = NSCustomTouchBarItem(identifier: .init("com.dearamy.KeyboardClean.touchbar.escape-space"))
        let emptyView = NSView(frame: NSRect(x: 0, y: 0, width: 48, height: 30))
        emptyView.widthAnchor.constraint(equalToConstant: 48).isActive = true
        escapeSpace.view = emptyView

        let bar = NSTouchBar()
        bar.templateItems = [indicator, escapeSpace]
        bar.defaultItemIdentifiers = [indicator.identifier]
        bar.principalItemIdentifier = indicator.identifier
        bar.escapeKeyReplacementItemIdentifier = escapeSpace.identifier

        guard beforePresent() else { return .unavailable }
        guard present(bar) else { return .unavailable }
        self.bar = bar
        return .presented
    }

    func stop() -> Bool {
        guard let bar else { return true }
        self.bar = nil
        if dismiss(bar) { return true }
        self.bar = bar
        return false
    }
}
