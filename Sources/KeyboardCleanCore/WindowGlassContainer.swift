import AppKit

/// Native macOS window container: real `NSGlassEffectView` on macOS 26+ (clipped to its continuous corner radius so active-window internal glass shadows never bleed into borderless panel corners) with a crisp rounded `NSVisualEffectView` fallback on macOS 13–15.
@MainActor
public enum WindowGlassContainer {
    public static func make(wrapping contentView: NSView, size: CGSize, cornerRadius: CGFloat) -> NSView {
        contentView.frame = NSRect(origin: .zero, size: size)
        contentView.autoresizingMask = [.width, .height]

#if compiler(>=6.2)
        if #available(macOS 26.0, *) {
            return ClippedGlassContainerView(
                frame: NSRect(origin: .zero, size: size),
                cornerRadius: cornerRadius,
                contentView: contentView
            )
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

    public static func makeRoundedMaskImage(size: CGSize, cornerRadius: CGFloat) -> NSImage {
        let safeSize = NSSize(width: max(2, size.width), height: max(2, size.height))
        let bounds = NSRect(origin: .zero, size: safeSize)
        let clampedRadius = clampedCornerRadius(cornerRadius, for: safeSize)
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

    static func clampedCornerRadius(_ cornerRadius: CGFloat, for size: CGSize) -> CGFloat {
        min(max(0, cornerRadius), min(size.width, size.height) * 0.5)
    }
}

#if compiler(>=6.2)
@available(macOS 26.0, *)
@MainActor
private final class ClippedGlassContainerView: NSView {
    private let glassView: NSGlassEffectView
    private let requestedCornerRadius: CGFloat
    private var lastAppliedSize: CGSize = .zero

    init(frame: NSRect, cornerRadius: CGFloat, contentView: NSView) {
        requestedCornerRadius = cornerRadius
        let clampedRadius = WindowGlassContainer.clampedCornerRadius(cornerRadius, for: frame.size)
        let glass = NSGlassEffectView(frame: NSRect(origin: .zero, size: frame.size))
        glass.autoresizingMask = [.width, .height]
        glass.style = .regular
        glass.cornerRadius = clampedRadius
        glass.contentView = contentView
        glassView = glass
        super.init(frame: frame)
        wantsLayer = true
        clipsToBounds = true
        addSubview(glass)
        applyClippingMask()
    }

    @available(*, unavailable)
    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override var wantsUpdateLayer: Bool { true }

    override func makeBackingLayer() -> CALayer {
        let layer = super.makeBackingLayer()
        applyClippingMask(to: layer)
        return layer
    }

    override func updateLayer() {
        applyClippingMask()
    }

    override func layout() {
        super.layout()
        glassView.frame = bounds
        applyClippingMask()
        if bounds.size != lastAppliedSize {
            lastAppliedSize = bounds.size
            window?.invalidateShadow()
        }
    }

    private func applyClippingMask(to targetLayer: CALayer? = nil) {
        let clampedRadius = WindowGlassContainer.clampedCornerRadius(requestedCornerRadius, for: bounds.size)
        if glassView.cornerRadius != clampedRadius {
            glassView.cornerRadius = clampedRadius
        }
        guard let layer = targetLayer ?? self.layer else { return }
        layer.backgroundColor = NSColor.clear.cgColor
        layer.cornerRadius = clampedRadius
        layer.cornerCurve = .continuous
        layer.masksToBounds = true
    }
}
#endif
