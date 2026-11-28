import AppKit

/// Native macOS window container: real `NSGlassEffectView` on macOS 26+ with a crisp rounded `NSVisualEffectView` fallback on macOS 13–15.
@MainActor
public enum WindowGlassContainer {
    public static func make(wrapping contentView: NSView, size: CGSize, cornerRadius: CGFloat) -> NSView {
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

    public static func makeRoundedMaskImage(size: CGSize, cornerRadius: CGFloat) -> NSImage {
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
