import AppKit
import XCTest
@testable import KeyboardClean
@testable import KeyboardCleanCore

@MainActor
final class WindowPresentationTests: XCTestCase {
    func testReadyDisplayUsesNormalNonFloatingWindow() {
        let presentation = WindowPresentation.forDisplay(.ready)
        XCTAssertFalse(presentation.isFloating)
        XCTAssertEqual(presentation.level, .normal)
        XCTAssertEqual(presentation.collectionBehavior, [.moveToActiveSpace])
        XCTAssertFalse(presentation.isNonActivating)
        XCTAssertTrue(presentation.canBecomeMain)
        XCTAssertTrue(presentation.activatesOnShow)
    }

    func testPreparingAndLockedDisplaysUseFloatingCleaningHUD() {
        let preparing = WindowPresentation.forDisplay(.preparing)
        let locked = WindowPresentation.forDisplay(.locked(
            targets: .keyboardOnly,
            shortcut: .defaultLock,
            seconds: 60,
            deadline: 160,
            holdProgress: 0
        ))

        for presentation in [preparing, locked] {
            XCTAssertTrue(presentation.isFloating)
            XCTAssertEqual(presentation.level, .floating)
            XCTAssertEqual(presentation.collectionBehavior, [.canJoinAllSpaces, .fullScreenAuxiliary])
            XCTAssertTrue(presentation.isNonActivating)
            XCTAssertFalse(presentation.canBecomeMain)
            XCTAssertFalse(presentation.activatesOnShow)
        }
    }

    func testApplyingPresentationTogglesPanelBetweenNormalAndFloating() {
        let panel = NSPanel(
            contentRect: NSRect(x: 0, y: 0, width: 320, height: 240),
            styleMask: [.borderless],
            backing: .buffered,
            defer: false
        )

        WindowPresentation.normal.apply(to: panel)
        XCTAssertFalse(panel.isFloatingPanel)
        XCTAssertEqual(panel.level, .normal)
        XCTAssertFalse(panel.styleMask.contains(.nonactivatingPanel))
        XCTAssertEqual(panel.collectionBehavior, [.moveToActiveSpace])

        WindowPresentation.cleaningHUD.apply(to: panel)
        XCTAssertTrue(panel.isFloatingPanel)
        XCTAssertEqual(panel.level, .floating)
        XCTAssertTrue(panel.styleMask.contains(.nonactivatingPanel))
        XCTAssertEqual(panel.collectionBehavior, [.canJoinAllSpaces, .fullScreenAuxiliary])

        WindowPresentation.normal.apply(to: panel)
        XCTAssertFalse(panel.isFloatingPanel)
        XCTAssertEqual(panel.level, .normal)
        XCTAssertFalse(panel.styleMask.contains(.nonactivatingPanel))
        XCTAssertEqual(panel.collectionBehavior, [.moveToActiveSpace])
    }

    func testWindowGlassContainerUsesNativeGlassOnMacOS26OrVisualEffectFallback() {
        let child = NSView(frame: .zero)
        let container = WindowGlassContainer.make(
            wrapping: child,
            size: CleaningView.size,
            cornerRadius: CleaningView.cornerRadius
        )

        XCTAssertEqual(container.frame.size, CleaningView.size)
#if compiler(>=6.2)
        if #available(macOS 26.0, *) {
            XCTAssertTrue(container.wantsLayer)
            XCTAssertTrue(container.clipsToBounds)
            XCTAssertEqual(container.layer?.cornerRadius ?? -1, CleaningView.cornerRadius, accuracy: 0.01)
            XCTAssertEqual(container.layer?.cornerCurve, .continuous)
            XCTAssertEqual(container.layer?.masksToBounds, true)

            guard let glass = container.subviews.first as? NSGlassEffectView else {
                return XCTFail("Expected clipped container wrapping NSGlassEffectView on macOS 26+")
            }
            XCTAssertEqual(glass.frame, container.bounds)
            XCTAssertEqual(glass.style, .regular)
            XCTAssertEqual(glass.cornerRadius, CleaningView.cornerRadius, accuracy: 0.01)
            XCTAssertTrue(glass.contentView === child)

            container.layoutSubtreeIfNeeded()
            container.setFrameSize(NSSize(width: 40, height: 40))
            container.layoutSubtreeIfNeeded()
            XCTAssertEqual(container.layer?.cornerRadius ?? -1, 20, accuracy: 0.01)
            XCTAssertEqual(glass.cornerRadius, 20, accuracy: 0.01)
            XCTAssertEqual(glass.frame, container.bounds)
            XCTAssertEqual(container.layer?.masksToBounds, true)

            container.setFrameSize(CleaningView.size)
            container.layoutSubtreeIfNeeded()
            XCTAssertEqual(container.layer?.cornerRadius ?? -1, CleaningView.cornerRadius, accuracy: 0.01)
            XCTAssertEqual(glass.cornerRadius, CleaningView.cornerRadius, accuracy: 0.01)
            XCTAssertEqual(glass.frame, container.bounds)
            XCTAssertEqual(container.layer?.masksToBounds, true)

            let zeroContainer = WindowGlassContainer.make(
                wrapping: NSView(frame: .zero),
                size: .zero,
                cornerRadius: CleaningView.cornerRadius
            )
            XCTAssertEqual(zeroContainer.layer?.cornerRadius ?? -1, 0, accuracy: 0.01)
            XCTAssertEqual((zeroContainer.subviews.first as? NSGlassEffectView)?.cornerRadius ?? -1, 0, accuracy: 0.01)

            let negativeContainer = WindowGlassContainer.make(
                wrapping: NSView(frame: .zero),
                size: CleaningView.size,
                cornerRadius: -12
            )
            XCTAssertEqual(negativeContainer.layer?.cornerRadius ?? -1, 0, accuracy: 0.01)
            XCTAssertEqual((negativeContainer.subviews.first as? NSGlassEffectView)?.cornerRadius ?? -1, 0, accuracy: 0.01)
            return
        }
#endif
        guard let effect = container as? NSVisualEffectView else {
            return XCTFail("Expected NSVisualEffectView on macOS 13–15")
        }
        XCTAssertEqual(effect.blendingMode, .behindWindow)
        XCTAssertEqual(effect.state, .active)
        XCTAssertNotNil(effect.maskImage)
        XCTAssertTrue(child.superview === effect)
    }
}
