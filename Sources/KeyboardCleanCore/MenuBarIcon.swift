import AppKit
import CoreGraphics

/// Vector-drawn macOS menu bar template icons matching KeyboardClean's sculpted K keycap brand.
public enum MenuBarIcon {
    public static let canvasSize = NSSize(width: 18, height: 18)

    public static func makeImage(locked: Bool, accessibilityDescription: String? = nil) -> NSImage {
        let image = NSImage(size: canvasSize, flipped: true) { rect in
            guard let context = NSGraphicsContext.current?.cgContext else { return false }
            draw(in: context, rect: rect, locked: locked)
            return true
        }
        image.isTemplate = true
        image.accessibilityDescription = accessibilityDescription
        return image
    }

    public static func draw(in context: CGContext, rect: CGRect, locked: Bool) {
        let scaleX = rect.width / canvasSize.width
        let scaleY = rect.height / canvasSize.height
        guard scaleX > 0, scaleY > 0 else { return }

        context.saveGState()
        context.translateBy(x: rect.minX, y: rect.minY)
        context.scaleBy(x: scaleX, y: scaleY)
        context.setShouldAntialias(true)

        if locked {
            drawLocked(in: context)
        } else {
            drawKeycap(in: context)
        }

        context.restoreGState()
    }

    // MARK: - Idle: Sculpted 3D Keycap + Carved Soft-Grotesk K

    private static func drawKeycap(in context: CGContext) {
        let ink = CGColor(gray: 0, alpha: 1)

        // Top keycap face with negative-space carved Soft-Grotesk K
        let faceWithK = CGMutablePath()
        faceWithK.addRoundedRect(
            in: CGRect(x: 2.15, y: 1.25, width: 13.70, height: 12.20),
            cornerWidth: 3.0,
            cornerHeight: 3.0
        )
        addCarvedK(to: faceWithK)

        context.setFillColor(ink)
        context.addPath(faceWithK)
        context.fillPath(using: .evenOdd)

        // Tactile lower keycap skirt separated by a uniform negative-space groove
        let skirt = CGMutablePath()
        skirt.move(to: CGPoint(x: 1.75, y: 12.15))
        skirt.addCurve(
            to: CGPoint(x: 5.75, y: 15.90),
            control1: CGPoint(x: 2.12, y: 14.48),
            control2: CGPoint(x: 3.60, y: 15.90)
        )
        skirt.addLine(to: CGPoint(x: 12.25, y: 15.90))
        skirt.addCurve(
            to: CGPoint(x: 16.25, y: 12.15),
            control1: CGPoint(x: 14.40, y: 15.90),
            control2: CGPoint(x: 15.88, y: 14.48)
        )

        context.setStrokeColor(ink)
        context.setLineWidth(1.45)
        context.setLineCap(.round)
        context.setLineJoin(.round)
        context.addPath(skirt)
        context.strokePath()
    }

    // MARK: - Locked / Cleaning Active: Diagonal Cleave + Rising Crystal Bubbles

    private static func drawLocked(in context: CGContext) {
        let ink = CGColor(gray: 0, alpha: 1)
        let recessedInk = CGColor(gray: 0, alpha: 0.36)

        // Isolate `.clear` cutouts in a transparency layer so drawing onto a non-empty context never erases the backdrop.
        context.beginTransparencyLayer(auxiliaryInfo: nil)
        defer { context.endTransparencyLayer() }

        // 1. Recessed bottom-right keycap outline (keeps balanced square silhouette)
        context.saveGState()
        let bottomClip = CGMutablePath()
        bottomClip.move(to: CGPoint(x: 18, y: 6.3))
        bottomClip.addQuadCurve(to: CGPoint(x: 5.7, y: 18), control: CGPoint(x: 11.5, y: 10.7))
        bottomClip.addLine(to: CGPoint(x: 18, y: 18))
        bottomClip.closeSubpath()
        context.addPath(bottomClip)
        context.clip()

        let recessedRim = CGMutablePath()
        recessedRim.addRoundedRect(
            in: CGRect(x: 2.35, y: 1.90, width: 13.30, height: 13.70),
            cornerWidth: 3.1,
            cornerHeight: 3.1
        )
        context.setStrokeColor(recessedInk)
        context.setLineWidth(1.25)
        context.addPath(recessedRim)
        context.strokePath()
        context.restoreGState()

        // 2. Raised top-left clean keycap half (K vertical stem & upper arm stay crisp)
        context.saveGState()
        let topClip = CGMutablePath()
        topClip.move(to: CGPoint(x: 0, y: 0))
        topClip.addLine(to: CGPoint(x: 18, y: 0))
        topClip.addLine(to: CGPoint(x: 18, y: 4.8))
        topClip.addQuadCurve(to: CGPoint(x: 4.2, y: 18), control: CGPoint(x: 10.6, y: 9.4))
        topClip.addLine(to: CGPoint(x: 0, y: 18))
        topClip.closeSubpath()
        context.addPath(topClip)
        context.clip()
        drawKeycap(in: context)
        context.restoreGState()

        // 3. Rising crystal bubbles with crisp halo separation and transparent specular glint
        let heroCenter = CGPoint(x: 12.20, y: 11.95)
        let heroRadius: CGFloat = 2.55
        let pearlCenter = CGPoint(x: 15.05, y: 8.15)
        let pearlRadius: CGFloat = 1.20

        context.saveGState()
        context.setBlendMode(.clear)
        context.fillEllipse(in: ellipseRect(center: heroCenter, radius: heroRadius + 0.50))
        context.fillEllipse(in: ellipseRect(center: pearlCenter, radius: pearlRadius + 0.45))
        context.restoreGState()

        context.setFillColor(ink)
        context.fillEllipse(in: ellipseRect(center: heroCenter, radius: heroRadius))
        context.fillEllipse(in: ellipseRect(center: pearlCenter, radius: pearlRadius))

        // Transparent specular glint arc inside the hero bubble
        context.saveGState()
        context.setBlendMode(.clear)
        let glint = CGMutablePath()
        glint.move(to: CGPoint(x: 11.00, y: 11.75))
        glint.addQuadCurve(to: CGPoint(x: 12.30, y: 10.62), control: CGPoint(x: 11.12, y: 10.72))
        context.setLineWidth(0.92)
        context.setLineCap(.round)
        context.addPath(glint)
        context.strokePath()
        context.restoreGState()
    }

    private static func ellipseRect(center: CGPoint, radius: CGFloat) -> CGRect {
        CGRect(x: center.x - radius, y: center.y - radius, width: radius * 2, height: radius * 2)
    }

    private static func addCarvedK(to path: CGMutablePath) {
        path.move(to: CGPoint(x: 6.26, y: 4.22))
        path.addCurve(
            to: CGPoint(x: 6.85, y: 3.70),
            control1: CGPoint(x: 6.26, y: 3.90),
            control2: CGPoint(x: 6.49, y: 3.70)
        )
        path.addLine(to: CGPoint(x: 7.26, y: 3.70))
        path.addCurve(
            to: CGPoint(x: 7.85, y: 4.22),
            control1: CGPoint(x: 7.62, y: 3.70),
            control2: CGPoint(x: 7.85, y: 3.90)
        )
        path.addLine(to: CGPoint(x: 7.85, y: 6.76))
        path.addLine(to: CGPoint(x: 10.36, y: 3.98))
        path.addCurve(
            to: CGPoint(x: 11.16, y: 3.70),
            control1: CGPoint(x: 10.60, y: 3.74),
            control2: CGPoint(x: 10.84, y: 3.70)
        )
        path.addLine(to: CGPoint(x: 11.64, y: 3.70))
        path.addCurve(
            to: CGPoint(x: 11.88, y: 4.34),
            control1: CGPoint(x: 12.00, y: 3.70),
            control2: CGPoint(x: 12.16, y: 4.02)
        )
        path.addLine(to: CGPoint(x: 9.52, y: 6.88))
        path.addLine(to: CGPoint(x: 12.08, y: 10.32))
        path.addCurve(
            to: CGPoint(x: 11.72, y: 10.96),
            control1: CGPoint(x: 12.32, y: 10.64),
            control2: CGPoint(x: 12.12, y: 10.96)
        )
        path.addLine(to: CGPoint(x: 11.16, y: 10.96))
        path.addCurve(
            to: CGPoint(x: 10.40, y: 10.56),
            control1: CGPoint(x: 10.80, y: 10.96),
            control2: CGPoint(x: 10.60, y: 10.84)
        )
        path.addLine(to: CGPoint(x: 8.48, y: 7.92))
        path.addLine(to: CGPoint(x: 7.85, y: 8.60))
        path.addLine(to: CGPoint(x: 7.85, y: 10.44))
        path.addCurve(
            to: CGPoint(x: 7.26, y: 10.96),
            control1: CGPoint(x: 7.85, y: 10.76),
            control2: CGPoint(x: 7.62, y: 10.96)
        )
        path.addLine(to: CGPoint(x: 6.85, y: 10.96))
        path.addCurve(
            to: CGPoint(x: 6.26, y: 10.44),
            control1: CGPoint(x: 6.49, y: 10.96),
            control2: CGPoint(x: 6.26, y: 10.76)
        )
        path.closeSubpath()
    }
}
