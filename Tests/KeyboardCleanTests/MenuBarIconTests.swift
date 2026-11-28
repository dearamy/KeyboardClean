import AppKit
import XCTest
@testable import KeyboardClean
@testable import KeyboardCleanCore

final class MenuBarIconTests: XCTestCase {
    func testIdleAndLockedIconsAreTemplateSized18Pt() {
        let idle = MenuBarIcon.makeImage(locked: false, accessibilityDescription: "KeyboardClean")
        let locked = MenuBarIcon.makeImage(locked: true, accessibilityDescription: "KeyboardClean — Cleaning Mode Active")

        XCTAssertTrue(idle.isTemplate)
        XCTAssertTrue(locked.isTemplate)
        XCTAssertEqual(idle.size, NSSize(width: 18, height: 18))
        XCTAssertEqual(locked.size, NSSize(width: 18, height: 18))
        XCTAssertEqual(idle.accessibilityDescription, "KeyboardClean")
        XCTAssertEqual(locked.accessibilityDescription, "KeyboardClean — Cleaning Mode Active")
    }

    func testIdleIconRendersOpaqueKeycapWithTransparentCarvedKAndSkirtGroove() {
        let pixels = rasterizeAlpha(locked: false, scale: 2)

        // Solid keycap face above the K
        XCTAssertGreaterThan(alpha(in: pixels, x: 9.0, y: 2.3, scale: 2), 230)
        // Carved K vertical stem is punched out (transparent)
        XCTAssertLessThan(alpha(in: pixels, x: 7.05, y: 7.2, scale: 2), 20)
        // Negative-space groove between top face and bottom skirt is transparent
        XCTAssertLessThan(alpha(in: pixels, x: 9.0, y: 14.3, scale: 2), 20)
        // Sculpted bottom keycap skirt is opaque
        XCTAssertGreaterThan(alpha(in: pixels, x: 9.0, y: 15.9, scale: 2), 220)
        // Outer corners remain transparent
        XCTAssertEqual(alpha(in: pixels, x: 0.25, y: 0.25, scale: 2), 0)
    }

    func testLockedIconDiffersFromIdleAndRendersBubbleWithTransparentGlint() {
        let idlePixels = rasterizeAlpha(locked: false, scale: 2)
        let lockedPixels = rasterizeAlpha(locked: true, scale: 2)

        XCTAssertNotEqual(idlePixels, lockedPixels)

        // Top-left raised keycap stays solid and K stem stays carved out
        XCTAssertGreaterThan(alpha(in: lockedPixels, x: 4.5, y: 3.0, scale: 2), 230)
        XCTAssertLessThan(alpha(in: lockedPixels, x: 7.05, y: 7.2, scale: 2), 20)

        // Hero crystal bubble center is opaque while its specular glint arc is transparent
        XCTAssertGreaterThan(alpha(in: lockedPixels, x: 12.6, y: 12.4, scale: 2), 230)
        XCTAssertLessThan(alpha(in: lockedPixels, x: 11.4, y: 11.0, scale: 2), 80)

        // Rising companion pearl is opaque
        XCTAssertGreaterThan(alpha(in: lockedPixels, x: 15.05, y: 8.15, scale: 2), 220)
    }

    func testMakeImageDrawsRightSideUpAt1xAnd2x() {
        for scale in [1, 2] {
            let idlePixels = rasterizeViaNSImageDraw(locked: false, scale: scale)
            let lockedPixels = rasterizeViaNSImageDraw(locked: true, scale: scale)

            XCTAssertNotEqual(idlePixels, lockedPixels)

            // Verify upright orientation via NSImage.draw: top keycap face is near top (y=2.3),
            // groove is near bottom (y=14.3), and skirt is at bottom (y=15.9).
            XCTAssertGreaterThan(alpha(in: idlePixels, x: 9.0, y: 2.3, scale: scale), 200)
            XCTAssertLessThan(alpha(in: idlePixels, x: 7.05, y: 7.2, scale: scale), 30)
            XCTAssertLessThan(alpha(in: idlePixels, x: 9.0, y: 14.3, scale: scale), 40)
            XCTAssertGreaterThan(alpha(in: idlePixels, x: 9.0, y: 15.9, scale: scale), 180)

            // Verify locked orientation: solid keycap stays top-left, bubbles stay bottom-right.
            XCTAssertGreaterThan(alpha(in: lockedPixels, x: 4.5, y: 3.0, scale: scale), 200)
            XCTAssertLessThan(alpha(in: lockedPixels, x: 7.05, y: 7.2, scale: scale), 30)
            XCTAssertGreaterThan(alpha(in: lockedPixels, x: 12.6, y: 12.4, scale: scale), 200)
            XCTAssertGreaterThan(alpha(in: lockedPixels, x: 15.05, y: 8.15, scale: scale), 180)
        }
    }

    func testLockedIconTransparencyLayerPreservesExistingBackdrop() {
        let scale = 2
        let width = Int(MenuBarIcon.canvasSize.width) * scale
        let height = Int(MenuBarIcon.canvasSize.height) * scale
        var buffer = [UInt8](repeating: 0, count: width * height * 4)

        let sampled: (r: UInt8, a: UInt8)? = buffer.withUnsafeMutableBytes { rawBuffer in
            guard let baseAddress = rawBuffer.baseAddress else { return nil }
            let colorSpace = CGColorSpaceCreateDeviceRGB()
            guard let context = CGContext(
                data: baseAddress,
                width: width,
                height: height,
                bitsPerComponent: 8,
                bytesPerRow: width * 4,
                space: colorSpace,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
            ) else {
                return nil
            }

            // Fill opaque red backdrop before drawing locked icon
            context.setFillColor(CGColor(red: 1, green: 0, blue: 0, alpha: 1))
            context.fill(CGRect(x: 0, y: 0, width: width, height: height))

            context.translateBy(x: 0, y: CGFloat(height))
            context.scaleBy(x: CGFloat(scale), y: -CGFloat(scale))
            MenuBarIcon.draw(in: context, rect: CGRect(origin: .zero, size: MenuBarIcon.canvasSize), locked: true)

            let px = Int((11.4 * CGFloat(scale)).rounded(.down))
            let py = Int((11.0 * CGFloat(scale)).rounded(.down))
            let offset = (py * width + px) * 4
            let bytes = rawBuffer.bindMemory(to: UInt8.self)
            return (r: bytes[offset], a: bytes[offset + 3])
        }

        guard let sampled else {
            return XCTFail("Failed to create RGBA bitmap context")
        }
        // Glint cutout point inside hero bubble must still show opaque red backdrop (not alpha = 0)
        XCTAssertEqual(sampled.a, 255)
        XCTAssertGreaterThan(sampled.r, 180)
    }

    private func rasterizeAlpha(locked: Bool, scale: Int) -> [UInt8] {
        let width = Int(MenuBarIcon.canvasSize.width) * scale
        let height = Int(MenuBarIcon.canvasSize.height) * scale
        var buffer = [UInt8](repeating: 0, count: width * height * 4)

        return buffer.withUnsafeMutableBytes { rawBuffer in
            guard let baseAddress = rawBuffer.baseAddress else {
                XCTFail("Failed to access pixel buffer")
                return []
            }
            let colorSpace = CGColorSpaceCreateDeviceRGB()
            guard let context = CGContext(
                data: baseAddress,
                width: width,
                height: height,
                bitsPerComponent: 8,
                bytesPerRow: width * 4,
                space: colorSpace,
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue
            ) else {
                XCTFail("Failed to create RGBA bitmap context")
                return []
            }

            // Flip to top-left origin so sampling matches AppKit's flipped NSImage coordinate space
            context.translateBy(x: 0, y: CGFloat(height))
            context.scaleBy(x: CGFloat(scale), y: -CGFloat(scale))
            MenuBarIcon.draw(in: context, rect: CGRect(origin: .zero, size: MenuBarIcon.canvasSize), locked: locked)

            let bytes = rawBuffer.bindMemory(to: UInt8.self)
            return stride(from: 3, to: bytes.count, by: 4).map { bytes[$0] }
        }
    }

    private func rasterizeViaNSImageDraw(locked: Bool, scale: Int) -> [UInt8] {
        let width = Int(MenuBarIcon.canvasSize.width) * scale
        let height = Int(MenuBarIcon.canvasSize.height) * scale
        guard let rep = NSBitmapImageRep(
            bitmapDataPlanes: nil,
            pixelsWide: width,
            pixelsHigh: height,
            bitsPerSample: 8,
            samplesPerPixel: 4,
            hasAlpha: true,
            isPlanar: false,
            colorSpaceName: .deviceRGB,
            bytesPerRow: width * 4,
            bitsPerPixel: 32
        ) else {
            XCTFail("Failed to create NSBitmapImageRep")
            return []
        }
        rep.size = MenuBarIcon.canvasSize

        guard let graphicsContext = NSGraphicsContext(bitmapImageRep: rep) else {
            XCTFail("Failed to create NSGraphicsContext")
            return []
        }

        let previous = NSGraphicsContext.current
        NSGraphicsContext.current = graphicsContext
        defer { NSGraphicsContext.current = previous }

        let image = MenuBarIcon.makeImage(locked: locked)
        image.draw(
            in: NSRect(origin: .zero, size: MenuBarIcon.canvasSize),
            from: .zero,
            operation: .sourceOver,
            fraction: 1.0
        )
        graphicsContext.flushGraphics()

        guard let data = rep.bitmapData else {
            XCTFail("Missing bitmapData from NSBitmapImageRep")
            return []
        }
        let byteCount = width * height * 4
        let bytes = UnsafeBufferPointer(start: data, count: byteCount)
        return stride(from: 3, to: byteCount, by: 4).map { bytes[$0] }
    }

    private func alpha(in alphaPlane: [UInt8], x: CGFloat, y: CGFloat, scale: Int) -> UInt8 {
        let width = Int(MenuBarIcon.canvasSize.width) * scale
        let px = min(max(Int((x * CGFloat(scale)).rounded(.down)), 0), width - 1)
        let py = min(max(Int((y * CGFloat(scale)).rounded(.down)), 0), width - 1)
        return alphaPlane[py * width + px]
    }
}
