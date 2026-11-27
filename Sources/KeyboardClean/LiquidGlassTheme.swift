import AppKit
import CoreGraphics
import CoreImage
import CoreText
import SwiftUI

/// Physically exact spherical-cap volume fraction `q` in `[0, 1]` -> height fraction `z = h / (2r)` in `[0, 1]`.
/// Solves `q = z^2 * (3 - 2z)` analytically: `z = 0.5 - sin(asin(1 - 2q) / 3)`.
func sphericalCapHeightFraction(_ q: Double) -> Double {
    let qc = min(1.0, max(0.0, q))
    if qc <= 0.0 { return 0.0 }
    if qc >= 1.0 { return 1.0 }
    let arg = min(1.0, max(-1.0, 1.0 - 2.0 * qc))
    return min(1.0, max(0.0, 0.5 - sin(asin(arg) / 3.0)))
}

struct MacGlassLayout: Equatable {
    static let nominalSize = CGSize(width: 680, height: 588)

    let size: CGSize
    let slabRect: CGRect
    let slabRadius: CGFloat
    let slabThickness: CGFloat

    let headerRect: CGRect
    let iconBadgeRect: CGRect
    let backButtonRect: CGRect
    let titleRect: CGRect
    let settingsButtonRect: CGRect
    let closeButtonRect: CGRect

    // Ready Main View
    let lockSummaryRect: CGRect
    let durationPillRect: CGRect
    let primaryActionRect: CGRect
    let statusStripRect: CGRect
    let footerRect: CGRect

    // Permission Onboarding View
    let permissionCardRect: CGRect
    let permissionFinderPillRect: CGRect
    let permissionCheckPillRect: CGRect

    // Ready Settings View
    let settingsViewportRect: CGRect
    let lockCardRect: CGRect
    let lockKeyboardSwitchRect: CGRect
    let lockPointerSwitchRect: CGRect
    let shortcutCardRect: CGRect
    let shortcutWellRect: CGRect
    let shortcutRecordRect: CGRect
    let shortcutResetRect: CGRect
    let autoStartCardRect: CGRect
    let autoStartSwitchRect: CGRect
    let loginSettingsPillRect: CGRect

    // Locked / Preparing Liquid-Filled Crystal Sphere
    let dialCenter: CGPoint
    let dialOuterRadius: CGFloat
    let dialInnerRadius: CGFloat
    let dialAreaRect: CGRect
    let countdownTextRect: CGRect
    let dialTargetFontSize: CGFloat

    let holdSectionRect: CGRect
    let holdLabelRect: CGRect
    let holdBarRect: CGRect
    let lockedActionRect: CGRect
    let lockedFooterRect: CGRect

    enum Mode: Equatable {
        case readyMain(showsPermissionControls: Bool)
        case readySettings(showsLoginApproval: Bool)
        case preparing
        case locked(allowsPointerUnlock: Bool)
    }

    static func compute(size: CGSize = nominalSize, mode: Mode) -> MacGlassLayout {
        let w = max(1, size.width)
        let h = max(1, size.height)
        let gutterX: CGFloat = 22
        let gutterTop: CGFloat = 16
        let gutterBottom: CGFloat = 24
        let slabRadius: CGFloat = 38
        let slabThickness: CGFloat = 5.5
        let slabRect = CGRect(
            x: gutterX,
            y: gutterTop,
            width: max(1, w - gutterX * 2),
            height: max(1, h - gutterTop - gutterBottom)
        )

        let padX: CGFloat = 34
        let padY: CGFloat = 24
        let left = slabRect.minX + padX
        let right = slabRect.maxX - padX
        let contentW = max(1, right - left)

        let headerH: CGFloat = 44
        let headerRect = CGRect(x: left, y: slabRect.minY + padY, width: contentW, height: headerH)
        let btnSize: CGFloat = 36
        let btnTop = headerRect.midY - btnSize * 0.5

        let showClose: Bool
        switch mode {
        case .locked(let allowsPointerUnlock): showClose = allowsPointerUnlock
        default: showClose = true
        }
        let closeButtonRect = showClose
            ? CGRect(x: right - btnSize, y: btnTop, width: btnSize, height: btnSize)
            : .zero

        var iconBadgeRect: CGRect = .zero
        var backButtonRect: CGRect = .zero
        var settingsButtonRect: CGRect = .zero
        var titleLeft = left
        var titleRight = showClose ? closeButtonRect.minX - 10 : right

        switch mode {
        case .readySettings:
            backButtonRect = CGRect(x: left, y: btnTop, width: btnSize, height: btnSize)
            titleLeft = backButtonRect.maxX + 12
        case .readyMain(let showsPermissionControls):
            let badgeSize: CGFloat = 42
            iconBadgeRect = CGRect(x: left, y: headerRect.midY - badgeSize * 0.5, width: badgeSize, height: badgeSize)
            titleLeft = iconBadgeRect.maxX + 12
            if !showsPermissionControls {
                let gearRight = showClose ? closeButtonRect.minX - 10 : right
                settingsButtonRect = CGRect(x: gearRight - btnSize, y: btnTop, width: btnSize, height: btnSize)
                titleRight = settingsButtonRect.minX - 10
            }
        case .preparing, .locked:
            let badgeSize: CGFloat = 42
            iconBadgeRect = CGRect(x: left, y: headerRect.midY - badgeSize * 0.5, width: badgeSize, height: badgeSize)
            titleLeft = iconBadgeRect.maxX + 12
        }

        let titleRect = CGRect(
            x: titleLeft,
            y: headerRect.minY,
            width: max(1, titleRight - titleLeft),
            height: headerRect.height
        )

        let bodyTop = headerRect.maxY + 20
        let bodyBottom = slabRect.maxY - padY

        var lockSummaryRect: CGRect = .zero
        var durationPillRect: CGRect = .zero
        var primaryActionRect: CGRect = .zero
        var statusStripRect: CGRect = .zero
        var footerRect: CGRect = .zero

        var permissionCardRect: CGRect = .zero
        var permissionFinderPillRect: CGRect = .zero
        var permissionCheckPillRect: CGRect = .zero

        var settingsViewportRect: CGRect = .zero
        var lockCardRect: CGRect = .zero
        var lockKeyboardSwitchRect: CGRect = .zero
        var lockPointerSwitchRect: CGRect = .zero
        var shortcutCardRect: CGRect = .zero
        var shortcutWellRect: CGRect = .zero
        var shortcutRecordRect: CGRect = .zero
        var shortcutResetRect: CGRect = .zero
        var autoStartCardRect: CGRect = .zero
        var autoStartSwitchRect: CGRect = .zero
        var loginSettingsPillRect: CGRect = .zero

        var dialCenter = CGPoint(x: left + contentW * 0.5, y: bodyTop + 170)
        var dialOuterRadius: CGFloat = 0
        var dialInnerRadius: CGFloat = 0
        var dialAreaRect: CGRect = .zero
        var countdownTextRect: CGRect = .zero
        var dialTargetFontSize: CGFloat = 116

        var holdSectionRect: CGRect = .zero
        var holdLabelRect: CGRect = .zero
        var holdBarRect: CGRect = .zero
        var lockedActionRect: CGRect = .zero
        var lockedFooterRect: CGRect = .zero

        switch mode {
        case .readyMain(let showsPermissionControls):
            let gap: CGFloat = 24
            let footerH: CGFloat = 34
            let actionH: CGFloat = 54
            let footerTop = max(bodyTop + 1, bodyBottom - footerH)
            footerRect = CGRect(x: left, y: footerTop, width: contentW, height: footerH)

            let heroBottom = max(bodyTop + 1, footerTop - 12)
            let heroAvail = max(1, heroBottom - bodyTop)

            if showsPermissionControls {
                let cardH: CGFloat = min(210, max(130, heroAvail - actionH - gap))
                let clusterH = cardH + gap + actionH
                let topAir = max(0, (heroAvail - clusterH) * 0.40)
                let y = bodyTop + topAir
                permissionCardRect = CGRect(x: left, y: y, width: contentW, height: cardH)
                let ctaY = permissionCardRect.maxY + gap
                let ctaW: CGFloat = min(264, contentW)
                primaryActionRect = CGRect(x: left, y: ctaY, width: ctaW, height: actionH)
                permissionFinderPillRect = CGRect(x: left, y: footerRect.minY, width: 172, height: footerH)
                permissionCheckPillRect = CGRect(x: right - 126, y: footerRect.minY, width: 126, height: footerH)
            } else {
                let summaryH: CGFloat = min(204, max(140, heroAvail - actionH - gap))
                let clusterH = summaryH + gap + actionH
                let topAir = max(0, (heroAvail - clusterH) * 0.44)
                let y = bodyTop + topAir
                lockSummaryRect = CGRect(x: left, y: y, width: contentW, height: summaryH)
                durationPillRect = CGRect(
                    x: lockSummaryRect.maxX - 26 - 134,
                    y: lockSummaryRect.minY + 23,
                    width: 134,
                    height: 22
                )
                let ctaY = lockSummaryRect.maxY + gap
                let ctaW: CGFloat = min(228, max(160, contentW * 0.40))
                primaryActionRect = CGRect(x: left, y: ctaY, width: ctaW, height: actionH)
                statusStripRect = CGRect(
                    x: primaryActionRect.maxX + 18,
                    y: ctaY,
                    width: max(1, right - (primaryActionRect.maxX + 18)),
                    height: actionH
                )
            }

        case .readySettings(let showsLoginApproval):
            settingsViewportRect = CGRect(x: left, y: bodyTop, width: contentW, height: max(1, bodyBottom - bodyTop))
            let gap: CGFloat = 14
            let innerPad: CGFloat = 18
            let swW: CGFloat = 50
            let swH: CGFloat = 26

            // Card 1: What to Lock
            let lockHeaderH: CGFloat = 22
            let lockRowH: CGFloat = 44
            let lockNoteH: CGFloat = 22
            let lockCardH: CGFloat = 12 + lockHeaderH + 6 + lockRowH * 2 + 6 + lockNoteH + 10
            var y = bodyTop
            lockCardRect = CGRect(x: left, y: y, width: contentW, height: lockCardH)
            let row1Top = lockCardRect.minY + 12 + lockHeaderH + 6
            let row2Top = row1Top + lockRowH
            lockKeyboardSwitchRect = CGRect(
                x: right - innerPad - swW,
                y: row1Top + (lockRowH - swH) * 0.5,
                width: swW,
                height: swH
            )
            lockPointerSwitchRect = CGRect(
                x: right - innerPad - swW,
                y: row2Top + (lockRowH - swH) * 0.5,
                width: swW,
                height: swH
            )
            y = lockCardRect.maxY + gap

            // Card 2: Lock & Unlock Shortcut
            let scHeaderH: CGFloat = 22
            let scRowH: CGFloat = 38
            let scFeedbackH: CGFloat = 22
            let scCardH: CGFloat = 12 + scHeaderH + 8 + scRowH + 8 + scFeedbackH + 10
            shortcutCardRect = CGRect(x: left, y: y, width: contentW, height: scCardH)
            let scRowTop = shortcutCardRect.minY + 12 + scHeaderH + 8
            let resetW: CGFloat = 78
            let recordW: CGFloat = 104
            let btnGap: CGFloat = 8
            shortcutResetRect = CGRect(x: right - innerPad - resetW, y: scRowTop, width: resetW, height: scRowH)
            shortcutRecordRect = CGRect(
                x: shortcutResetRect.minX - btnGap - recordW,
                y: scRowTop,
                width: recordW,
                height: scRowH
            )
            shortcutWellRect = CGRect(
                x: left + innerPad,
                y: scRowTop,
                width: max(1, shortcutRecordRect.minX - 10 - (left + innerPad)),
                height: scRowH
            )
            y = shortcutCardRect.maxY + gap

            // Card 3: Launch at Login
            let autoCardH: CGFloat = showsLoginApproval ? 94 : 74
            autoStartCardRect = CGRect(x: left, y: y, width: contentW, height: autoCardH)
            let autoSwTop = showsLoginApproval
                ? autoStartCardRect.minY + 14
                : autoStartCardRect.midY - swH * 0.5
            autoStartSwitchRect = CGRect(x: right - innerPad - swW, y: autoSwTop, width: swW, height: swH)
            if showsLoginApproval {
                loginSettingsPillRect = CGRect(
                    x: autoStartCardRect.minX + innerPad,
                    y: autoStartCardRect.maxY - 30,
                    width: 196,
                    height: 24
                )
            }

        case .preparing, .locked:
            let showActionBtn: Bool
            let isLocked: Bool
            switch mode {
            case .preparing:
                showActionBtn = true
                isLocked = false
            case .locked(let allowsPointerUnlock):
                showActionBtn = allowsPointerUnlock
                isLocked = true
            default:
                showActionBtn = false
                isLocked = false
            }

            let gap: CGFloat = 11
            let bottomH: CGFloat = showActionBtn ? 44 : 24
            let holdH: CGFloat = isLocked ? 34 : 24
            let stageBottom = max(bodyTop + 32, bodyBottom - bottomH - holdH - gap * 2)
            let stageH = max(32, stageBottom - bodyTop)
            let sphereDiam = max(28, floor(min(min(contentW, stageH), 336)))

            dialOuterRadius = sphereDiam * 0.5
            dialInnerRadius = max(10, dialOuterRadius - 6)
            dialCenter = CGPoint(x: left + contentW * 0.5, y: bodyTop + stageH * 0.5)
            dialAreaRect = CGRect(
                x: dialCenter.x - dialOuterRadius,
                y: dialCenter.y - dialOuterRadius,
                width: sphereDiam,
                height: sphereDiam
            )
            let safeChordW = max(20, dialInnerRadius * 1.68)
            let digitH = max(16, dialInnerRadius * 0.96)
            dialTargetFontSize = min(118, max(14, sphereDiam * 0.345))
            countdownTextRect = CGRect(
                x: dialCenter.x - safeChordW * 0.5,
                y: dialCenter.y - digitH * 0.5,
                width: safeChordW,
                height: digitH
            )

            let holdTop = stageBottom + gap
            holdSectionRect = CGRect(x: left, y: holdTop, width: contentW, height: holdH)
            if isLocked {
                let barH: CGFloat = 9
                let barGap: CGFloat = 4
                holdLabelRect = CGRect(x: left, y: holdTop, width: contentW, height: max(1, holdH - barH - barGap))
                holdBarRect = CGRect(x: left, y: holdSectionRect.maxY - barH, width: contentW, height: barH)
            } else {
                holdLabelRect = holdSectionRect
            }

            let footerTop = holdSectionRect.maxY + gap
            if showActionBtn {
                let btnW = min(260, contentW)
                lockedActionRect = CGRect(x: left + (contentW - btnW) * 0.5, y: footerTop, width: btnW, height: bottomH)
                primaryActionRect = lockedActionRect
            } else {
                lockedFooterRect = CGRect(x: left, y: footerTop, width: contentW, height: bottomH)
            }
        }

        return MacGlassLayout(
            size: CGSize(width: w, height: h),
            slabRect: slabRect,
            slabRadius: slabRadius,
            slabThickness: slabThickness,
            headerRect: headerRect,
            iconBadgeRect: iconBadgeRect,
            backButtonRect: backButtonRect,
            titleRect: titleRect,
            settingsButtonRect: settingsButtonRect,
            closeButtonRect: closeButtonRect,
            lockSummaryRect: lockSummaryRect,
            durationPillRect: durationPillRect,
            primaryActionRect: primaryActionRect,
            statusStripRect: statusStripRect,
            footerRect: footerRect,
            permissionCardRect: permissionCardRect,
            permissionFinderPillRect: permissionFinderPillRect,
            permissionCheckPillRect: permissionCheckPillRect,
            settingsViewportRect: settingsViewportRect,
            lockCardRect: lockCardRect,
            lockKeyboardSwitchRect: lockKeyboardSwitchRect,
            lockPointerSwitchRect: lockPointerSwitchRect,
            shortcutCardRect: shortcutCardRect,
            shortcutWellRect: shortcutWellRect,
            shortcutRecordRect: shortcutRecordRect,
            shortcutResetRect: shortcutResetRect,
            autoStartCardRect: autoStartCardRect,
            autoStartSwitchRect: autoStartSwitchRect,
            loginSettingsPillRect: loginSettingsPillRect,
            dialCenter: dialCenter,
            dialOuterRadius: dialOuterRadius,
            dialInnerRadius: dialInnerRadius,
            dialAreaRect: dialAreaRect,
            countdownTextRect: countdownTextRect,
            dialTargetFontSize: dialTargetFontSize,
            holdSectionRect: holdSectionRect,
            holdLabelRect: holdLabelRect,
            holdBarRect: holdBarRect,
            lockedActionRect: lockedActionRect,
            lockedFooterRect: lockedFooterRect
        )
    }
}

struct MacGlassPalette {
    let isDark: Bool
    let reduceTransparency: Bool
    let increaseContrast: Bool

    var textPrimary: Color {
        isDark ? Color(red: 0.957, green: 0.984, blue: 1.0) : Color(red: 0.039, green: 0.122, blue: 0.208)
    }
    var textSecondary: Color {
        isDark ? Color(red: 0.784, green: 0.886, blue: 0.957) : Color(red: 0.106, green: 0.231, blue: 0.353)
    }
    var textMuted: Color {
        isDark ? Color(red: 0.549, green: 0.667, blue: 0.800) : Color(red: 0.259, green: 0.392, blue: 0.518)
    }
    var accentIcon: Color {
        isDark ? Color(red: 0.447, green: 1.0, blue: 0.941) : Color(red: 0.043, green: 0.424, blue: 0.878)
    }
    var warningAccent: Color {
        isDark ? Color(red: 0.984, green: 0.749, blue: 0.141) : Color(red: 0.706, green: 0.325, blue: 0.035)
    }
    var textBackplateShadow: Color {
        isDark ? Color(red: 0.02, green: 0.055, blue: 0.11, opacity: 0.72)
               : Color(red: 0.965, green: 0.988, blue: 1.0, opacity: 0.82)
    }
}

/// Generates cached 5-layer Translucent Molded-Crystal Countdown Numerals via CoreGraphics + CoreImage (Metal-backed),
/// matching Windows `ensureCarvedCountdownBitmap` 1:1 (translucent hollow-core crystal body, outer-only separation shadow,
/// all-around inner glass Fresnel rim, top-left specular bevel, bottom-right refracted rim & aqua light-piping).
@MainActor
final class TranslucentCrystalDigitsCache {
    static let shared = TranslucentCrystalDigitsCache()

    struct Key: Hashable, Sendable {
        let text: String
        let widthInt: Int
        let heightInt: Int
        let fontInt: Int
        let scaleInt: Int
        let isDark: Bool
        let opaque: Bool
    }

    private struct FontSizeKey: Hashable {
        let widthInt: Int
        let heightInt: Int
        let fontInt: Int
    }

    private let renderQueue = DispatchQueue(label: "local.keyboardclean.digitsRender", qos: .userInteractive)
    private nonisolated(unsafe) let ciContext = CIContext(options: [.useSoftwareRenderer: false])
    private var cachedKey: Key?
    private var cachedImage: NSImage?
    private var fontSizeCache: [FontSizeKey: CGFloat] = [:]

    func makeKey(text: String, boxSize: CGSize, targetFontSize: CGFloat, scale: CGFloat,
                 isDark: Bool, opaque: Bool) -> Key {
        let sc = max(1.0, min(3.0, scale))
        return Key(
            text: text,
            widthInt: Int(boxSize.width.rounded()),
            heightInt: Int(boxSize.height.rounded()),
            fontInt: Int((targetFontSize * 2).rounded()),
            scaleInt: Int((sc * 10).rounded()),
            isDark: isDark,
            opaque: opaque
        )
    }

    func cachedImage(for key: Key) -> NSImage? {
        key == cachedKey ? cachedImage : nil
    }

    func renderAsync(text: String, boxSize: CGSize, targetFontSize: CGFloat, scale: CGFloat,
                     isDark: Bool, opaque: Bool) async -> NSImage? {
        let sc = max(1.0, min(3.0, scale))
        let key = makeKey(text: text, boxSize: boxSize, targetFontSize: targetFontSize,
                          scale: sc, isDark: isDark, opaque: opaque)
        if key == cachedKey, let cachedImage { return cachedImage }

        let fontSize = resolvedFontSize(for: boxSize, target: targetFontSize)
        let ctx = ciContext
        let result: NSImage? = await withCheckedContinuation { continuation in
            renderQueue.async {
                let img = Self.renderDigitsOffMain(
                    ciContext: ctx,
                    text: text,
                    boxSize: boxSize,
                    fontSize: fontSize,
                    scale: sc,
                    isDark: isDark,
                    opaque: opaque
                )
                continuation.resume(returning: img)
            }
        }
        if let result {
            cachedKey = key
            cachedImage = result
        }
        return result
    }

    private nonisolated static func makeDisplayFont(size: CGFloat) -> NSFont {
        let base = NSFont.monospacedDigitSystemFont(ofSize: size, weight: .semibold)
        if let rounded = base.fontDescriptor.withDesign(.rounded),
           let f = NSFont(descriptor: rounded, size: size) {
            return f
        }
        return base
    }

    private func resolvedFontSize(for boxSize: CGSize, target: CGFloat) -> CGFloat {
        let fKey = FontSizeKey(
            widthInt: Int(boxSize.width.rounded()),
            heightInt: Int(boxSize.height.rounded()),
            fontInt: Int((target * 2).rounded())
        )
        if let cached = fontSizeCache[fKey] { return cached }

        var fontSize = max(14, target)
        let anchor = "10:00" as NSString
        for _ in 0..<4 {
            let font = Self.makeDisplayFont(size: fontSize)
            let measured = anchor.size(withAttributes: [.font: font])
            var factor: CGFloat = 1.0
            if measured.width > boxSize.width * 0.96 {
                factor = min(factor, (boxSize.width * 0.94) / max(1, measured.width))
            }
            if measured.height > boxSize.height * 0.94 {
                factor = min(factor, (boxSize.height * 0.92) / max(1, measured.height))
            }
            if factor < 0.995 {
                fontSize = max(12, fontSize * factor)
            } else {
                break
            }
        }
        fontSizeCache[fKey] = fontSize
        return fontSize
    }

    private nonisolated static func renderDigitsOffMain(
        ciContext: CIContext, text: String, boxSize: CGSize, fontSize: CGFloat,
        scale: CGFloat, isDark: Bool, opaque: Bool
    ) -> NSImage? {
        let margin: CGFloat = 18
        let totalW = max(16, boxSize.width + margin * 2)
        let totalH = max(16, boxSize.height + margin * 2)
        let pxW = max(16, Int((totalW * scale).rounded()))
        let pxH = max(16, Int((totalH * scale).rounded()))
        let font = makeDisplayFont(size: fontSize)

        let colorSpace = CGColorSpaceCreateDeviceRGB()
        let bitmapInfo = CGImageAlphaInfo.premultipliedLast.rawValue
        guard let maskCtx = CGContext(
            data: nil,
            width: pxW,
            height: pxH,
            bitsPerComponent: 8,
            bytesPerRow: 0,
            space: colorSpace,
            bitmapInfo: bitmapInfo
        ) else { return nil }

        maskCtx.scaleBy(x: scale, y: scale)
        maskCtx.clear(CGRect(x: 0, y: 0, width: totalW, height: totalH))

        let attrStr = NSAttributedString(string: text, attributes: [
            .font: font,
            .foregroundColor: NSColor.white
        ])
        let line = CTLineCreateWithAttributedString(attrStr)
        let bounds = CTLineGetBoundsWithOptions(line, [.useGlyphPathBounds])
        let drawX = (totalW - bounds.width) * 0.5 - bounds.origin.x
        let drawY = (totalH - bounds.height) * 0.5 - bounds.origin.y
        maskCtx.textPosition = CGPoint(x: drawX, y: drawY)
        CTLineDraw(line, maskCtx)

        guard let maskCG = maskCtx.makeImage() else { return nil }
        let maskCI = CIImage(cgImage: maskCG)
        let fullRect = CGRect(x: 0, y: 0, width: pxW, height: pxH)
        let bigRect = fullRect.insetBy(dx: -48 * scale, dy: -48 * scale)

        // Vertical crystal gradient floor image (rendered in CGContext, then masked with maskCI)
        guard let floorCtx = CGContext(
            data: nil,
            width: pxW,
            height: pxH,
            bitsPerComponent: 8,
            bytesPerRow: 0,
            space: colorSpace,
            bitmapInfo: bitmapInfo
        ) else { return nil }

        let topA: CGFloat = opaque ? 0.95 : (isDark ? 0.46 : 0.44)
        let botA: CGFloat = opaque ? 0.95 : 0.28
        let topCol = isDark
            ? CGColor(red: 0.957, green: 0.988, blue: 1.0, alpha: topA)
            : CGColor(red: 0.059, green: 0.169, blue: 0.267, alpha: topA)
        let botCol = isDark
            ? CGColor(red: 0.824, green: 0.933, blue: 0.976, alpha: botA)
            : CGColor(red: 0.102, green: 0.239, blue: 0.361, alpha: botA)

        if let grad = CGGradient(colorsSpace: colorSpace, colors: [topCol, botCol] as CFArray, locations: [0.0, 1.0]) {
            // CoreGraphics Y points UP: top of digits is high Y, bottom is low Y
            let topY = CGFloat(pxH) * 0.82
            let botY = CGFloat(pxH) * 0.18
            floorCtx.drawLinearGradient(
                grad,
                start: CGPoint(x: 0, y: topY),
                end: CGPoint(x: 0, y: botY),
                options: [.drawsBeforeStartLocation, .drawsAfterEndLocation]
            )
        }
        guard let floorGradCG = floorCtx.makeImage() else { return nil }
        let floorCI = CIImage(cgImage: floorGradCG)
            .applyingFilter("CISourceInCompositing", parameters: [kCIInputBackgroundImageKey: maskCI])

        let s = min(1.25, max(0.30, fontSize / 116.0)) * scale

        func outerRim(_ color: CIColor, dx: CGFloat, dy: CGFloat, blur: CGFloat) -> CIImage {
            // dy > 0 is screen-down -> CoreImage Y shift is -dy
            let shifted = maskCI.transformed(by: CGAffineTransform(translationX: dx, y: -dy))
            let blurred = shifted
                .applyingFilter("CIGaussianBlur", parameters: [kCIInputRadiusKey: blur])
                .cropped(to: fullRect)
            let tinted = CIImage(color: color)
                .cropped(to: fullRect)
                .applyingFilter("CISourceInCompositing", parameters: [kCIInputBackgroundImageKey: blurred])
            return tinted.applyingFilter("CISourceOutCompositing", parameters: [kCIInputBackgroundImageKey: maskCI])
        }

        func innerWall(_ color: CIColor, dx: CGFloat, dy: CGFloat, blur: CGFloat) -> CIImage {
            let inv = CIImage(color: color)
                .cropped(to: bigRect)
                .applyingFilter("CISourceOutCompositing", parameters: [kCIInputBackgroundImageKey: maskCI])
            let shifted = inv.transformed(by: CGAffineTransform(translationX: dx, y: -dy))
            let blurred = shifted
                .applyingFilter("CIGaussianBlur", parameters: [kCIInputRadiusKey: blur])
                .cropped(to: fullRect)
            return blurred.applyingFilter("CISourceInCompositing", parameters: [kCIInputBackgroundImageKey: maskCI])
        }

        var acc = CIImage(color: CIColor(red: 0, green: 0, blue: 0, alpha: 0)).cropped(to: fullRect)

        // Layer A & B: Outer-only optical separation shadow + sunlit rim catchlight (never muddies interior!)
        if !isDark {
            acc = outerRim(CIColor(red: 0.965, green: 0.988, blue: 1.0, alpha: 0.42), dx: 0, dy: 0, blur: 2.8 * s)
                .composited(over: acc)
            acc = outerRim(CIColor(red: 0.02, green: 0.10, blue: 0.20, alpha: 0.30), dx: 1.2 * s, dy: 2.4 * s, blur: 2.6 * s)
                .composited(over: acc)
            acc = outerRim(CIColor(red: 1.0, green: 1.0, blue: 1.0, alpha: 0.72), dx: 1.35 * s, dy: 1.75 * s, blur: 0.65 * s)
                .composited(over: acc)
        } else {
            acc = outerRim(CIColor(red: 0.01, green: 0.04, blue: 0.09, alpha: 0.54), dx: 1.0 * s, dy: 2.3 * s, blur: 3.4 * s)
                .composited(over: acc)
            acc = outerRim(CIColor(red: 0.01, green: 0.04, blue: 0.09, alpha: 0.52), dx: -1.0 * s, dy: -1.35 * s, blur: 0.90 * s)
                .composited(over: acc)
            acc = outerRim(CIColor(red: 0.76, green: 0.96, blue: 1.0, alpha: 0.36), dx: 1.15 * s, dy: 1.45 * s, blur: 0.65 * s)
                .composited(over: acc)
        }

        // Layer C: Translucent molded-crystal vertical tint body
        acc = floorCI.composited(over: acc)

        // Layer D: All-around inner glass Fresnel rim (hollow-core clarity, gleaming grazing walls!)
        let fresnelCol = isDark
            ? CIColor(red: 0.88, green: 0.98, blue: 1.0, alpha: 0.54)
            : CIColor(red: 0.96, green: 0.99, blue: 1.0, alpha: 0.64)
        acc = innerWall(fresnelCol, dx: 0, dy: 0, blur: (isDark ? 1.55 : 1.45) * s).composited(over: acc)

        // Layer E: 3D embossed glass bevel — bright top-left specular + deep bottom-right rim + aqua light piping
        let lipCol = isDark
            ? CIColor(red: 1.0, green: 1.0, blue: 1.0, alpha: 0.92)
            : CIColor(red: 0.941, green: 0.992, blue: 1.0, alpha: 0.88)
        let shCol = isDark
            ? CIColor(red: 0.012, green: 0.063, blue: 0.125, alpha: 0.48)
            : CIColor(red: 0.016, green: 0.075, blue: 0.133, alpha: 0.54)
        acc = innerWall(lipCol, dx: 1.55 * s, dy: 2.05 * s, blur: 0.85 * s).composited(over: acc)
        acc = innerWall(shCol, dx: -1.75 * s, dy: -2.25 * s, blur: 1.15 * s).composited(over: acc)
        acc = innerWall(
            CIColor(red: 0.52, green: 0.95, blue: 1.0, alpha: isDark ? 0.42 : 0.34),
            dx: -0.95 * s, dy: -1.25 * s, blur: 0.70 * s
        ).composited(over: acc)

        guard let outCG = ciContext.createCGImage(acc, from: fullRect) else { return nil }
        return NSImage(cgImage: outCG, size: NSSize(width: totalW, height: totalH))
    }
}
