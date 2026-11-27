import AppKit
import Carbon.HIToolbox
import SwiftUI

struct CleaningView: View {
    static let size = MacGlassLayout.nominalSize

    @MainActor private static let bundledAppIcon: NSImage? = Bundle.main
        .url(forResource: "AppIcon", withExtension: "icns")
        .flatMap(NSImage.init(contentsOf:))
    @MainActor private static let bundledLockedIcon: NSImage? = Bundle.main
        .url(forResource: "AppIconLocked", withExtension: "icns")
        .flatMap(NSImage.init(contentsOf:))

    @ObservedObject var controller: SessionController
    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.displayScale) private var displayScale
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency
    @Environment(\.colorSchemeContrast) private var colorSchemeContrast

    private enum ControlID: Hashable {
        case back, settings, close
        case summaryCard, primaryCta
        case permissionFinder, permissionCheck
        case kbSwitch, ptrSwitch, autoStartSwitch
        case shortcutWell, shortcutChange, shortcutReset, loginSettings
    }

    @State private var hovered: ControlID?
    @State private var pressed: ControlID?
    @State private var isMetalAvailable = true
    @State private var renderedDigits: (key: TranslucentCrystalDigitsCache.Key, image: NSImage)?

    private var isDark: Bool { colorScheme == .dark }
    private var isOpaque: Bool { reduceTransparency || colorSchemeContrast == .increased }
    private var needsSolidControls: Bool { isOpaque || !isMetalAvailable }
    private var palette: MacGlassPalette {
        MacGlassPalette(
            isDark: isDark,
            reduceTransparency: reduceTransparency,
            increaseContrast: colorSchemeContrast == .increased
        )
    }

    private var currentMode: MacGlassLayout.Mode {
        switch controller.display {
        case .ready:
            if controller.isShowingSettings && controller.canStart {
                return .readySettings(showsLoginApproval: controller.needsLoginItemsApproval)
            }
            return .readyMain(showsPermissionControls: controller.notice?.showsPermissionControls == true)
        case .preparing:
            return .preparing
        case let .locked(targets, _, _, _):
            return .locked(allowsPointerUnlock: targets.allowsPointerUnlock)
        }
    }

    private var layout: MacGlassLayout {
        MacGlassLayout.compute(size: Self.size, mode: currentMode)
    }

    private var isLocked: Bool {
        if case .locked = controller.display { return true }
        return false
    }

    var body: some View {
        let L = layout
        let P = palette

        ZStack(alignment: .topLeading) {
            // Pass 1: Real-Time Metal Per-Pixel Optical Liquid Glass & Perturbation Engine
            LiquidGlassBackdropView(
                uniforms: buildUniforms(layout: L),
                animate: isLocked && !reduceMotion,
                reduceTransparency: isOpaque,
                onMetalAvailabilityChange: { available in
                    if isMetalAvailable != available {
                        isMetalAvailable = available
                    }
                }
            )
            .frame(width: Self.size.width, height: Self.size.height)

            if !isMetalAvailable {
                nonMetalChromeLayer(layout: L, palette: P)
                    .allowsHitTesting(false)
            }

            // Pass 2: Crisp Foreground Typography, Official AppIcon, Icons, Droplet Knobs & Translucent Crystal Numerals
            headerLayer(layout: L, palette: P)

            switch controller.display {
            case .ready:
                if controller.isShowingSettings && controller.canStart {
                    settingsLayer(layout: L, palette: P)
                } else if controller.notice?.showsPermissionControls == true {
                    permissionLayer(layout: L, palette: P)
                } else {
                    readyMainLayer(layout: L, palette: P)
                }
            case .preparing:
                preparingLayer(layout: L, palette: P)
            case let .locked(targets, shortcut, seconds, holdProgress):
                lockedLayer(
                    layout: L,
                    palette: P,
                    targets: targets,
                    shortcut: shortcut,
                    seconds: seconds,
                    holdProgress: holdProgress
                )
            }
        }
        .frame(width: Self.size.width, height: Self.size.height, alignment: .topLeading)
        .background(ShortcutRecorderMonitor(controller: controller))
        .task(id: digitsCacheKey(layout: L)) {
            guard let key = digitsCacheKey(layout: L) else {
                renderedDigits = nil
                return
            }
            if let hit = TranslucentCrystalDigitsCache.shared.cachedImage(for: key) {
                renderedDigits = (key, hit)
                return
            }
            let rendered = await TranslucentCrystalDigitsCache.shared.renderAsync(
                text: key.text,
                boxSize: L.countdownTextRect.size,
                targetFontSize: L.dialTargetFontSize,
                scale: displayScale,
                isDark: isDark,
                opaque: needsSolidControls
            )
            if !Task.isCancelled {
                if let rendered {
                    renderedDigits = (key, rendered)
                } else {
                    renderedDigits = nil
                }
            }
        }
    }

    private func digitsCacheKey(layout L: MacGlassLayout) -> TranslucentCrystalDigitsCache.Key? {
        guard case let .locked(_, _, seconds, _) = controller.display else { return nil }
        let text = String(format: "%d:%02d", seconds / 60, seconds % 60)
        return TranslucentCrystalDigitsCache.shared.makeKey(
            text: text,
            boxSize: L.countdownTextRect.size,
            targetFontSize: L.dialTargetFontSize,
            scale: displayScale,
            isDark: isDark,
            opaque: needsSolidControls
        )
    }

    // MARK: - Header

    @ViewBuilder
    private func headerLayer(layout L: MacGlassLayout, palette P: MacGlassPalette) -> some View {
        let isSettings = controller.display == .ready && controller.isShowingSettings && controller.canStart
        let title: String = {
            if isSettings { return "Settings" }
            switch controller.display {
            case .ready: return "KeyboardClean"
            case .preparing: return "Starting Cleaning"
            case .locked: return "Cleaning in Progress"
            }
        }()

        if !L.backButtonRect.isEmpty {
            glassControl(id: .back, rect: L.backButtonRect, action: controller.closeSettings) {
                Image(systemName: "arrow.left")
                    .font(.system(size: 15, weight: .semibold))
                    .foregroundStyle(P.textPrimary)
                    .opticalTextShadow(P)
            }
            .accessibilityLabel("Back")
        }

        if !L.iconBadgeRect.isEmpty {
            headerIconView(palette: P)
                .frame(width: L.iconBadgeRect.width, height: L.iconBadgeRect.height)
                .position(x: L.iconBadgeRect.midX, y: L.iconBadgeRect.midY)
                .accessibilityHidden(true)
        }

        Text(title)
            .font(.system(size: 20, weight: .semibold, design: .rounded))
            .foregroundStyle(P.textPrimary)
            .lineLimit(1)
            .truncationMode(.tail)
            .opticalTextShadow(P)
            .frame(width: L.titleRect.width, height: L.titleRect.height, alignment: .leading)
            .position(x: L.titleRect.midX, y: L.titleRect.midY)
            .accessibilityAddTraits(.isHeader)

        if !L.settingsButtonRect.isEmpty {
            glassControl(id: .settings, rect: L.settingsButtonRect, disabled: !controller.canStart,
                         action: controller.openSettings) {
                Image(systemName: "gearshape")
                    .font(.system(size: 15, weight: .medium))
                    .foregroundStyle(P.textPrimary)
                    .opticalTextShadow(P)
            }
            .accessibilityLabel("Settings")
        }

        if !L.closeButtonRect.isEmpty {
            glassControl(id: .close, rect: L.closeButtonRect, action: controller.endFromWindow) {
                Image(systemName: "xmark")
                    .font(.system(size: 13.5, weight: .semibold))
                    .foregroundStyle(P.textPrimary)
                    .opticalTextShadow(P)
            }
            .accessibilityLabel("Close to Menu Bar")
        }
    }

    @ViewBuilder
    private func headerIconView(palette P: MacGlassPalette) -> some View {
        let iconImg = isLocked ? Self.bundledLockedIcon : Self.bundledAppIcon
        if let iconImg {
            Image(nsImage: iconImg)
                .resizable()
                .interpolation(.high)
                .aspectRatio(contentMode: .fit)
                .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
        } else {
            Image(systemName: isLocked ? "lock.fill" : "keyboard")
                .font(.system(size: 20, weight: .semibold))
                .foregroundStyle(P.accentIcon)
        }
    }

    // MARK: - Ready Main View

    @ViewBuilder
    private func readyMainLayer(layout L: MacGlassLayout, palette P: MacGlassPalette) -> some View {
        let durLabel = controller.targets.includesPointer ? "Auto-unlock 01:00" : "Auto-unlock 10:00"
        let travel: CGFloat = (pressed == .summaryCard) ? 1.2 : 0.0

        // Hero Thick-Glass Lock Summary Card (click to open Settings)
        glassControl(id: .summaryCard, rect: L.lockSummaryRect, disabled: !controller.canStart,
                     action: controller.openSettings) {
            VStack(alignment: .leading, spacing: 0) {
                HStack(alignment: .center, spacing: 10) {
                    if controller.targets.includesKeyboard {
                        Image(systemName: "keyboard")
                            .font(.system(size: 17, weight: .medium))
                            .foregroundStyle(P.accentIcon)
                            .opticalTextShadow(P)
                    }
                    if controller.targets.includesPointer {
                        Image(systemName: "computermouse")
                            .font(.system(size: 17, weight: .medium))
                            .foregroundStyle(P.accentIcon)
                            .opticalTextShadow(P)
                    }
                    Spacer(minLength: 8)
                    Text(durLabel)
                        .font(.system(size: 11.5, weight: .medium))
                        .foregroundStyle(P.textPrimary)
                        .opticalTextShadow(P)
                        .frame(width: 134, height: 22)
                }
                .padding(.top, 22)

                Text(controller.targets.title)
                    .font(.system(size: 17, weight: .semibold))
                    .foregroundStyle(P.textPrimary)
                    .opticalTextShadow(P)
                    .padding(.top, 16)

                Text(controller.targets.help)
                    .font(.system(size: 13, weight: .regular))
                    .foregroundStyle(P.textSecondary)
                    .opticalTextShadow(P)
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                    .padding(.top, 10)

                Spacer(minLength: 6)

                Rectangle()
                    .fill(isDark ? Color.white.opacity(0.14) : Color(red: 0.05, green: 0.24, blue: 0.43, opacity: 0.16))
                    .frame(height: 1)

                Text("Click to customize what gets locked, shortcut, or startup ›")
                    .font(.system(size: 12.5, weight: .medium))
                    .foregroundStyle(P.textSecondary)
                    .opticalTextShadow(P)
                    .padding(.top, 10)
                    .padding(.bottom, 16)
            }
            .padding(.horizontal, 26)
            .frame(width: L.lockSummaryRect.width, height: L.lockSummaryRect.height, alignment: .topLeading)
            .offset(y: travel)
        }
        .accessibilityLabel("Lock Contents: \(controller.targets.title)")

        // Translucent Jelly-Crystal Primary CTA ("Start Cleaning")
        primaryJellyButton(
            title: "Start Cleaning",
            rect: L.primaryActionRect,
            enabled: controller.canStart,
            palette: P,
            action: controller.startCleaning
        )

        // Status / Guidance / Notice next to CTA
        let statusLine: String = {
            if let notice = controller.notice { return notice.message }
            if let tb = controller.touchBarNotice { return tb }
            if let check = controller.permissionCheck { return check.summary }
            if !controller.shortcutAvailable { return "Shortcut is in use by another app. Change it in Settings." }
            return "Press \(controller.shortcut.label), then release all keys to start."
        }()
        let isWarn = (controller.notice != nil || controller.touchBarNotice != nil || !controller.shortcutAvailable)

        Text(statusLine)
            .font(.system(size: 12.5, weight: .regular))
            .foregroundStyle(isWarn ? P.warningAccent : P.textSecondary)
            .opticalTextShadow(P)
            .lineLimit(3)
            .frame(width: L.statusStripRect.width, height: L.statusStripRect.height, alignment: .leading)
            .position(x: L.statusStripRect.midX, y: L.statusStripRect.midY)

        // Footer Row: Shortcut Glass Keycaps (left) + Touch ID note (right)
        HStack(spacing: 10) {
            Text("Shortcut")
                .font(.system(size: 12.5, weight: .medium))
                .foregroundStyle(P.textSecondary)
                .opticalTextShadow(P)
            glassKeycapRow(parts: shortcutParts(for: controller.shortcut), palette: P, glowing: false)
                .accessibilityLabel(controller.shortcut.spokenLabel)
            Spacer(minLength: 10)
            if controller.targets.includesKeyboard {
                HStack(spacing: 5) {
                    Image(systemName: "touchid")
                        .font(.system(size: 12, weight: .medium))
                    Text("Touch ID can still lock your Mac")
                        .font(.system(size: 11.5, weight: .regular))
                }
                .foregroundStyle(P.textSecondary)
                .opticalTextShadow(P)
            }
        }
        .frame(width: L.footerRect.width, height: L.footerRect.height, alignment: .leading)
        .position(x: L.footerRect.midX, y: L.footerRect.midY)
    }

    // MARK: - Permission Onboarding View

    @ViewBuilder
    private func permissionLayer(layout L: MacGlassLayout, palette P: MacGlassPalette) -> some View {
        let isTap = (controller.notice == .tapUnavailable)

        VStack(alignment: .leading, spacing: 12) {
            HStack(spacing: 8) {
                Image(systemName: "hand.raised.circle")
                    .font(.system(size: 18, weight: .semibold))
                    .foregroundStyle(P.accentIcon)
                Text(isTap ? "Input Monitoring Needed" : "Accessibility Access Needed")
                    .font(.system(size: 16, weight: .semibold))
                    .foregroundStyle(P.textPrimary)
            }
            .opticalTextShadow(P)

            if let msg = controller.notice?.message {
                Text(msg)
                    .font(.system(size: 13.5, weight: .regular))
                    .foregroundStyle(P.textSecondary)
                    .opticalTextShadow(P)
                    .fixedSize(horizontal: false, vertical: true)
            }

            if let check = controller.permissionCheck {
                VStack(alignment: .leading, spacing: 3) {
                    Text(check.summary)
                        .font(.system(size: 13, weight: .semibold))
                        .foregroundStyle(P.textPrimary)
                    Text("Checked at \(check.checkedAt.formatted(.dateTime.hour().minute().second()))")
                        .font(.system(size: 12, weight: .regular))
                        .foregroundStyle(P.textSecondary)
                }
                .opticalTextShadow(P)
            }
        }
        .padding(24)
        .frame(width: L.permissionCardRect.width, height: L.permissionCardRect.height, alignment: .topLeading)
        .position(x: L.permissionCardRect.midX, y: L.permissionCardRect.midY)

        primaryJellyButton(
            title: isTap ? "Open Input Monitoring" : "Open Privacy & Security",
            rect: L.primaryActionRect,
            enabled: true,
            palette: P,
            action: isTap ? InputAccess.openInputMonitoringSettings : InputAccess.openAccessibilitySettings
        )

        glassControl(id: .permissionFinder, rect: L.permissionFinderPillRect, action: InputAccess.revealApp) {
            Text("Show App in Finder")
                .font(.system(size: 12.5, weight: .medium))
                .foregroundStyle(P.textPrimary)
                .opticalTextShadow(P)
        }

        glassControl(id: .permissionCheck, rect: L.permissionCheckPillRect, action: controller.checkPermissionAgain) {
            Text("Check Again")
                .font(.system(size: 12.5, weight: .medium))
                .foregroundStyle(P.textPrimary)
                .opticalTextShadow(P)
        }
    }

    // MARK: - Settings View

    @ViewBuilder
    private func settingsLayer(layout L: MacGlassLayout, palette P: MacGlassPalette) -> some View {
        let innerPad: CGFloat = 18

        // Card 1: What to Lock
        VStack(alignment: .leading, spacing: 0) {
            Text("What to Lock")
                .font(.system(size: 15, weight: .semibold))
                .foregroundStyle(P.textPrimary)
                .opticalTextShadow(P)
                .frame(height: 22, alignment: .leading)
                .padding(.top, 12)

            VStack(alignment: .leading, spacing: 2) {
                Text(controller.hasTouchBarDisplay ? "Keyboard (includes Touch Bar)" : "Keyboard")
                    .font(.system(size: 13.5, weight: .medium))
                    .foregroundStyle(P.textPrimary)
                Text("Blocks typing, modifiers, and media keys")
                    .font(.system(size: 12, weight: .regular))
                    .foregroundStyle(P.textSecondary)
            }
            .opticalTextShadow(P)
            .frame(maxWidth: L.lockCardRect.width - innerPad * 2 - 64, minHeight: 44, maxHeight: 44, alignment: .leading)
            .padding(.top, 6)

            VStack(alignment: .leading, spacing: 2) {
                Text("Trackpad & Mouse")
                    .font(.system(size: 13.5, weight: .medium))
                    .foregroundStyle(P.textPrimary)
                Text("Blocks pointer clicks, movement, scrolling, and gestures")
                    .font(.system(size: 12, weight: .regular))
                    .foregroundStyle(P.textSecondary)
            }
            .opticalTextShadow(P)
            .frame(maxWidth: L.lockCardRect.width - innerPad * 2 - 64, minHeight: 44, maxHeight: 44, alignment: .leading)

            Text(controller.lockGuardNotice ? "At least one item must stay selected." : controller.targets.help)
                .font(.system(size: 11.5, weight: .regular))
                .foregroundStyle(controller.lockGuardNotice ? P.warningAccent : P.textSecondary)
                .opticalTextShadow(P)
                .lineLimit(1)
                .truncationMode(.tail)
                .padding(.top, 6)
        }
        .padding(.horizontal, innerPad)
        .frame(width: L.lockCardRect.width, height: L.lockCardRect.height, alignment: .topLeading)
        .position(x: L.lockCardRect.midX, y: L.lockCardRect.midY)

        crystalToggleHitTarget(
            id: .kbSwitch,
            rect: L.lockKeyboardSwitchRect,
            isOn: controller.targets.keyboard,
            label: "Lock Keyboard",
            action: { controller.setLockKeyboard(!controller.targets.keyboard) }
        )

        crystalToggleHitTarget(
            id: .ptrSwitch,
            rect: L.lockPointerSwitchRect,
            isOn: controller.targets.pointer,
            label: "Lock Trackpad and Mouse",
            action: { controller.setLockPointer(!controller.targets.pointer) }
        )

        // Card 2: Lock & Unlock Shortcut
        VStack(alignment: .leading, spacing: 0) {
            Text("Lock & Unlock Shortcut (hold 2s to unlock)")
                .font(.system(size: 15, weight: .semibold))
                .foregroundStyle(P.textPrimary)
                .opticalTextShadow(P)
                .frame(height: 22, alignment: .leading)
                .padding(.top, 12)

            Spacer(minLength: 46)

            let scNote: String = {
                if let fb = controller.shortcutFeedback { return fb }
                if controller.isRecordingShortcut {
                    return "Press ⌘ + another modifier + letter, number, or Space (Esc to cancel)."
                }
                if !controller.shortcutAvailable {
                    return "Current shortcut is in use by another app."
                }
                return "Press & release to lock · Hold 2 seconds to unlock."
            }()
            let scWarn = controller.shortcutFeedbackIsError || !controller.shortcutAvailable

            Text(scNote)
                .font(.system(size: 11.5, weight: .regular))
                .foregroundStyle(scWarn ? P.warningAccent : P.textSecondary)
                .opticalTextShadow(P)
                .lineLimit(1)
                .truncationMode(.tail)
                .padding(.bottom, 10)
        }
        .padding(.horizontal, innerPad)
        .frame(width: L.shortcutCardRect.width, height: L.shortcutCardRect.height, alignment: .topLeading)
        .position(x: L.shortcutCardRect.midX, y: L.shortcutCardRect.midY)

        // Shortcut Keycap Well
        glassControl(id: .shortcutWell, rect: L.shortcutWellRect) {
            if controller.isRecordingShortcut {
                controller.cancelShortcutRecording()
            } else {
                controller.beginShortcutRecording()
            }
        } content: {
            HStack(spacing: 6) {
                if controller.isRecordingShortcut {
                    let mods = modifierParts(for: controller.recordingModifiers)
                    if mods.isEmpty {
                        Text("Press shortcut…")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(P.textSecondary)
                            .opticalTextShadow(P)
                    } else {
                        glassKeycapRow(parts: mods, palette: P, glowing: true)
                        Text("+ …")
                            .font(.system(size: 13, weight: .semibold))
                            .foregroundStyle(P.accentIcon)
                            .opticalTextShadow(P)
                    }
                } else {
                    glassKeycapRow(parts: shortcutParts(for: controller.shortcut), palette: P, glowing: false)
                }
                Spacer(minLength: 0)
            }
            .padding(.horizontal, 12)
            .frame(width: L.shortcutWellRect.width, height: L.shortcutWellRect.height, alignment: .leading)
        }
        .accessibilityLabel(controller.shortcut.spokenLabel)

        glassControl(id: .shortcutChange, rect: L.shortcutRecordRect) {
            if controller.isRecordingShortcut {
                controller.cancelShortcutRecording()
            } else {
                controller.beginShortcutRecording()
            }
        } content: {
            Text(controller.isRecordingShortcut ? "Cancel" : "Change")
                .font(.system(size: 13, weight: .medium))
                .foregroundStyle(P.textPrimary)
                .opticalTextShadow(P)
        }

        let canReset = controller.canResetShortcut && !controller.isRecordingShortcut
        glassControl(id: .shortcutReset, rect: L.shortcutResetRect, disabled: !canReset,
                     action: controller.resetShortcutToDefault) {
            Text("Reset")
                .font(.system(size: 13, weight: .medium))
                .foregroundStyle(canReset ? P.textPrimary : P.textMuted)
                .opticalTextShadow(P)
        }

        // Card 3: Launch at Login
        VStack(alignment: .leading, spacing: 3) {
            Text("Launch at Login")
                .font(.system(size: 15, weight: .semibold))
                .foregroundStyle(P.textPrimary)
                .opticalTextShadow(P)

            let loginSub: String = {
                if let fb = controller.loginFeedback { return fb }
                if controller.needsLoginItemsApproval {
                    return "Waiting for approval in System Settings › Login Items."
                }
                return "Keep the shortcut available automatically after signing in"
            }()
            let loginWarn = (controller.loginFeedback != nil || controller.needsLoginItemsApproval)

            Text(loginSub)
                .font(.system(size: 12, weight: .regular))
                .foregroundStyle(loginWarn ? P.warningAccent : P.textSecondary)
                .opticalTextShadow(P)
                .lineLimit(1)
                .truncationMode(.tail)
        }
        .padding(.horizontal, innerPad)
        .padding(.top, controller.needsLoginItemsApproval ? 12 : 16)
        .frame(width: L.autoStartCardRect.width - 74, height: L.autoStartCardRect.height, alignment: .topLeading)
        .position(x: L.autoStartCardRect.minX + (L.autoStartCardRect.width - 74) * 0.5, y: L.autoStartCardRect.midY)

        crystalToggleHitTarget(
            id: .autoStartSwitch,
            rect: L.autoStartSwitchRect,
            isOn: controller.isLaunchAtLoginEnabled,
            label: "Launch at Login",
            action: { controller.setLaunchAtLogin(!controller.isLaunchAtLoginEnabled) }
        )

        if !L.loginSettingsPillRect.isEmpty {
            glassControl(id: .loginSettings, rect: L.loginSettingsPillRect, action: controller.openLoginItemsSettings) {
                Text("Open Login Items Settings")
                    .font(.system(size: 11.5, weight: .medium))
                    .foregroundStyle(P.textPrimary)
                    .opticalTextShadow(P)
            }
        }
    }

    // MARK: - Preparing & Locked Liquid-Filled Crystal Sphere Views

    @ViewBuilder
    private func preparingLayer(layout L: MacGlassLayout, palette P: MacGlassPalette) -> some View {
        Text("Release Keys")
            .font(.system(size: 32, weight: .semibold, design: .rounded))
            .foregroundStyle(P.textPrimary)
            .opticalTextShadow(P)
            .frame(width: L.countdownTextRect.width, height: L.countdownTextRect.height)
            .position(x: L.countdownTextRect.midX, y: L.countdownTextRect.midY)

        Text(controller.targets.includesPointer
             ? "Release \(controller.shortcut.label) and any held pointer buttons to start cleaning."
             : "Release \(controller.shortcut.label) to start cleaning.")
            .font(.system(size: 12.5, weight: .medium))
            .foregroundStyle(P.textSecondary)
            .opticalTextShadow(P)
            .multilineTextAlignment(.center)
            .frame(width: L.holdSectionRect.width, height: L.holdSectionRect.height)
            .position(x: L.holdSectionRect.midX, y: L.holdSectionRect.midY)

        primaryJellyButton(
            title: "Cancel",
            rect: L.lockedActionRect,
            enabled: true,
            palette: P,
            action: controller.endFromWindow
        )
    }

    @ViewBuilder
    private func lockedLayer(layout L: MacGlassLayout, palette P: MacGlassPalette,
                             targets: LockTargets, shortcut: CleaningShortcut,
                             seconds: Int, holdProgress: Double) -> some View {
        let ratio = min(1.0, max(0.0, Double(seconds) / max(1.0, targets.duration)))

        // Rising translucent crystal micro-bubbles inside liquid volume
        if !isOpaque && !reduceMotion && ratio > 0.06 {
            TimelineView(.animation(minimumInterval: 1.0 / 30.0)) { timeline in
                let t = timeline.date.timeIntervalSinceReferenceDate
                liquidMicroBubblesCanvas(layout: L, q: ratio, time: t)
            }
            .frame(width: Self.size.width, height: Self.size.height)
            .allowsHitTesting(false)
        }

        // Giant 116pt Translucent Molded-Crystal Countdown Numerals (rendered asynchronously off body!)
        let digitsText = String(format: "%d:%02d", seconds / 60, seconds % 60)
        let currentKey = digitsCacheKey(layout: L)
        let activeDigitsImg: NSImage? = {
            guard let currentKey else { return nil }
            if let hit = TranslucentCrystalDigitsCache.shared.cachedImage(for: currentKey) {
                return hit
            }
            if let renderedDigits, renderedDigits.key == currentKey {
                return renderedDigits.image
            }
            return nil
        }()
        Group {
            if let img = activeDigitsImg {
                Image(nsImage: img)
                    .resizable()
                    .interpolation(.high)
                    .frame(width: L.countdownTextRect.width + 36, height: L.countdownTextRect.height + 36)
            } else {
                Text(digitsText)
                    .font(.system(size: L.dialTargetFontSize, weight: .semibold, design: .rounded).monospacedDigit())
                    .foregroundStyle(P.textPrimary.opacity(needsSolidControls ? 1.0 : 0.45))
            }
        }
        .position(x: L.countdownTextRect.midX, y: L.countdownTextRect.midY)
        .allowsHitTesting(false)
        .accessibilityLabel("\(seconds) seconds remaining")

        // Independent Touch Bar lock failure warning (visible in BOTH keyboard-only AND full-lock modes!)
        if let tbWarning = controller.touchBarNotice {
            HStack(spacing: 5) {
                Image(systemName: "exclamationmark.triangle.fill")
                    .font(.system(size: 11, weight: .semibold))
                Text(tbWarning)
                    .font(.system(size: 11.5, weight: .medium))
                    .lineLimit(1)
                    .truncationMode(.tail)
            }
            .foregroundStyle(P.warningAccent)
            .opticalTextShadow(P)
            .padding(.horizontal, 10)
            .padding(.vertical, 4)
            .background(
                Capsule()
                    .fill(isDark ? Color.black.opacity(0.45) : Color.white.opacity(0.75))
            )
            .overlay(
                Capsule()
                    .strokeBorder(P.warningAccent.opacity(0.55), lineWidth: 1)
            )
            .position(x: L.dialCenter.x, y: L.headerRect.maxY + 10)
        }

        // Hold-to-unlock label + shortcut keycaps
        let isHolding = holdProgress > 0.005
        if isHolding {
            Text("Keep holding \(shortcut.label)…")
                .font(.system(size: 12.5, weight: .semibold))
                .foregroundStyle(P.textPrimary)
                .opticalTextShadow(P)
                .frame(width: L.holdLabelRect.width, height: L.holdLabelRect.height)
                .position(x: L.holdLabelRect.midX, y: L.holdLabelRect.midY)
        } else {
            HStack(spacing: 8) {
                Text("Hold 2s to unlock")
                    .font(.system(size: 12.5, weight: .medium))
                    .foregroundStyle(P.textPrimary)
                    .opticalTextShadow(P)
                Spacer(minLength: 8)
                glassKeycapRow(parts: shortcutParts(for: shortcut), palette: P, glowing: false)
                    .accessibilityLabel(shortcut.spokenLabel)
            }
            .frame(width: L.holdLabelRect.width, height: L.holdLabelRect.height)
            .position(x: L.holdLabelRect.midX, y: L.holdLabelRect.midY)
        }

        // Convex floating crystal droplet bead on the leading edge of hold progress groove
        if !isOpaque && holdProgress > 0.005 && !L.holdBarRect.isEmpty {
            let minFillX = L.holdBarRect.minX + L.holdBarRect.height
            let maxFillX = L.holdBarRect.maxX - 1
            let beadX = minFillX + (maxFillX - minFillX) * CGFloat(min(1, max(0, holdProgress)))
            let beadR = max(5.5, L.holdBarRect.height * 0.72)
            crystalWaterDropKnob(radius: beadR, onDark: isDark, luminous: true)
                .position(x: beadX, y: L.holdBarRect.midY)
                .allowsHitTesting(false)
        }

        // Bottom Action ("End Cleaning") when pointer stays unlocked, else centered status caption
        if !L.lockedActionRect.isEmpty {
            primaryJellyButton(
                title: "End Cleaning",
                rect: L.lockedActionRect,
                enabled: true,
                palette: P,
                action: controller.endFromWindow
            )
        } else if !L.lockedFooterRect.isEmpty {
            let caption: String = targets.includesKeyboard
                ? "Keyboard, trackpad & mouse paused · Touch ID can still lock your Mac"
                : "Trackpad & mouse paused · Keyboard stays active"
            Text(caption)
                .font(.system(size: 12, weight: .regular))
                .foregroundStyle(P.textSecondary)
                .opticalTextShadow(P)
                .lineLimit(1)
                .truncationMode(.tail)
                .frame(width: L.lockedFooterRect.width, height: L.lockedFooterRect.height)
                .position(x: L.lockedFooterRect.midX, y: L.lockedFooterRect.midY)
        }
    }

    // MARK: - Non-Metal Fallback Chrome (only rendered when Metal pipeline is unavailable)

    @ViewBuilder
    private func nonMetalChromeLayer(layout L: MacGlassLayout, palette P: MacGlassPalette) -> some View {
        let cardFill = isDark ? Color.white.opacity(0.08) : Color(red: 0.06, green: 0.22, blue: 0.38, opacity: 0.07)
        let cardStroke = isDark ? Color.white.opacity(0.24) : Color(red: 0.08, green: 0.28, blue: 0.48, opacity: 0.24)
        let pillFill = isDark ? Color.white.opacity(0.11) : Color.white.opacity(0.75)

        ForEach(Array([L.backButtonRect, L.settingsButtonRect, L.closeButtonRect].enumerated()), id: \.offset) { _, rect in
            if !rect.isEmpty {
                Circle()
                    .fill(pillFill)
                    .overlay(Circle().strokeBorder(cardStroke, lineWidth: 1))
                    .frame(width: rect.width, height: rect.height)
                    .position(x: rect.midX, y: rect.midY)
            }
        }

        switch controller.display {
        case .ready:
            if controller.isShowingSettings && controller.canStart {
                ForEach(Array([L.lockCardRect, L.shortcutCardRect, L.autoStartCardRect].enumerated()), id: \.offset) { _, rect in
                    if !rect.isEmpty {
                        RoundedRectangle(cornerRadius: 16, style: .continuous)
                            .fill(cardFill)
                            .overlay(RoundedRectangle(cornerRadius: 16, style: .continuous).strokeBorder(cardStroke, lineWidth: 1))
                            .frame(width: rect.width, height: rect.height)
                            .position(x: rect.midX, y: rect.midY)
                    }
                }
                ForEach(Array([L.shortcutWellRect, L.shortcutRecordRect, L.shortcutResetRect, L.loginSettingsPillRect].enumerated()), id: \.offset) { _, rect in
                    if !rect.isEmpty {
                        RoundedRectangle(cornerRadius: 10, style: .continuous)
                            .fill(pillFill)
                            .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(cardStroke, lineWidth: 1))
                            .frame(width: rect.width, height: rect.height)
                            .position(x: rect.midX, y: rect.midY)
                    }
                }
                let swItems: [(CGRect, Bool)] = [
                    (L.lockKeyboardSwitchRect, controller.targets.keyboard),
                    (L.lockPointerSwitchRect, controller.targets.pointer),
                    (L.autoStartSwitchRect, controller.isLaunchAtLoginEnabled)
                ]
                ForEach(Array(swItems.enumerated()), id: \.offset) { _, item in
                    if !item.0.isEmpty {
                        Capsule()
                            .fill(item.1 ? Color(red: 0.08, green: 0.56, blue: 0.88) : cardFill)
                            .overlay(Capsule().strokeBorder(cardStroke, lineWidth: 1))
                            .frame(width: item.0.width, height: item.0.height)
                            .position(x: item.0.midX, y: item.0.midY)
                    }
                }
            } else if controller.notice?.showsPermissionControls == true {
                RoundedRectangle(cornerRadius: 26, style: .continuous)
                    .fill(cardFill)
                    .overlay(RoundedRectangle(cornerRadius: 26, style: .continuous).strokeBorder(cardStroke, lineWidth: 1))
                    .frame(width: L.permissionCardRect.width, height: L.permissionCardRect.height)
                    .position(x: L.permissionCardRect.midX, y: L.permissionCardRect.midY)
                ForEach(Array([L.permissionFinderPillRect, L.permissionCheckPillRect].enumerated()), id: \.offset) { _, rect in
                    if !rect.isEmpty {
                        RoundedRectangle(cornerRadius: 10, style: .continuous)
                            .fill(pillFill)
                            .overlay(RoundedRectangle(cornerRadius: 10, style: .continuous).strokeBorder(cardStroke, lineWidth: 1))
                            .frame(width: rect.width, height: rect.height)
                            .position(x: rect.midX, y: rect.midY)
                    }
                }
            } else {
                RoundedRectangle(cornerRadius: 26, style: .continuous)
                    .fill(cardFill)
                    .overlay(RoundedRectangle(cornerRadius: 26, style: .continuous).strokeBorder(cardStroke, lineWidth: 1))
                    .frame(width: L.lockSummaryRect.width, height: L.lockSummaryRect.height)
                    .position(x: L.lockSummaryRect.midX, y: L.lockSummaryRect.midY)
                RoundedRectangle(cornerRadius: 11, style: .continuous)
                    .fill(pillFill)
                    .overlay(RoundedRectangle(cornerRadius: 11, style: .continuous).strokeBorder(cardStroke, lineWidth: 1))
                    .frame(width: L.durationPillRect.width, height: L.durationPillRect.height)
                    .position(x: L.durationPillRect.midX, y: L.durationPillRect.midY)
            }
        case .preparing:
            Circle()
                .fill(cardFill)
                .overlay(Circle().strokeBorder(cardStroke, lineWidth: 2))
                .frame(width: L.dialOuterRadius * 2, height: L.dialOuterRadius * 2)
                .position(x: L.dialCenter.x, y: L.dialCenter.y)
        case let .locked(targets, _, seconds, holdProgress):
            let q = min(1.0, max(0.0, Double(seconds) / max(1.0, targets.duration)))
            let fillFrac = CGFloat(sphericalCapHeightFraction(q))
            let urgent = seconds <= 10
            ZStack {
                Circle()
                    .fill(cardFill)
                Circle()
                    .fill(urgent ? Color(red: 0.90, green: 0.36, blue: 0.16, opacity: 0.45)
                                 : Color(red: 0.10, green: 0.54, blue: 0.90, opacity: 0.40))
                    .mask(
                        VStack(spacing: 0) {
                            Color.clear.frame(height: L.dialInnerRadius * 2 * (1.0 - fillFrac))
                            Color.white
                        }
                    )
                    .frame(width: L.dialInnerRadius * 2, height: L.dialInnerRadius * 2)
                Circle()
                    .strokeBorder(cardStroke, lineWidth: 2)
            }
            .frame(width: L.dialOuterRadius * 2, height: L.dialOuterRadius * 2)
            .position(x: L.dialCenter.x, y: L.dialCenter.y)

            if !L.holdBarRect.isEmpty {
                ZStack(alignment: .leading) {
                    Capsule().fill(cardFill)
                    Capsule()
                        .fill(Color(red: 0.12, green: 0.62, blue: 0.96))
                        .frame(width: max(0, L.holdBarRect.width * CGFloat(min(1, max(0, holdProgress)))))
                }
                .overlay(Capsule().strokeBorder(cardStroke, lineWidth: 1))
                .frame(width: L.holdBarRect.width, height: L.holdBarRect.height)
                .position(x: L.holdBarRect.midX, y: L.holdBarRect.midY)
            }
        }
    }

    // MARK: - Reusable Crystal Components

    private func liquidMicroBubblesCanvas(layout L: MacGlassLayout, q: Double, time: TimeInterval) -> some View {
        let cx = L.dialCenter.x
        let cy = L.dialCenter.y
        let r = L.dialInnerRadius
        let z = sphericalCapHeightFraction(q)
        let y0 = cy + r - 2.0 * r * CGFloat(z)
        let liqH = max(0, (cy + r) - y0)

        return Canvas { ctx, _ in
            guard liqH > 14 else { return }
            let seeds: [(CGFloat, CGFloat, CGFloat, CGFloat)] = [
                (-0.56, 0.14, 2.3, 0.23), (-0.34, 0.62, 1.8, 0.31), (-0.12, 0.38, 2.7, 0.19),
                ( 0.16, 0.80, 1.9, 0.27), ( 0.42, 0.26, 2.4, 0.22), ( 0.58, 0.55, 1.6, 0.35),
                (-0.46, 0.85, 1.5, 0.29), ( 0.04, 0.10, 2.1, 0.25), ( 0.28, 0.48, 1.7, 0.33),
                (-0.22, 0.72, 2.2, 0.21)
            ]
            for (idx, s) in seeds.enumerated() {
                let rawPhase = Double(s.1) + time * Double(s.3) * 0.40
                let cyc = rawPhase - floor(rawPhase)
                let by = (cy + r - 6) - CGFloat(cyc) * max(4, liqH - 12)
                let bx = cx + s.0 * r * 0.82 + sin(CGFloat(time) * 1.4 + CGFloat(idx) * 1.7) * 2.5
                let dx = bx - cx
                let dy = by - cy
                if dx * dx + dy * dy > (r - 8) * (r - 8) || by < y0 + 5 { continue }
                let fade = min(1.0, min(cyc * 5.0, (1.0 - cyc) * 4.0))
                let br = s.2
                ctx.fill(
                    Path(ellipseIn: CGRect(x: bx - br, y: by - br, width: br * 2, height: br * 2)),
                    with: .color(.white.opacity(0.32 * fade))
                )
                let hr = max(0.6, br * 0.34)
                ctx.fill(
                    Path(ellipseIn: CGRect(x: bx - br * 0.28 - hr, y: by - br * 0.28 - hr, width: hr * 2, height: hr * 2)),
                    with: .color(.white.opacity(0.90 * fade))
                )
            }
        }
    }

    private func primaryJellyButton(title: String, rect: CGRect, enabled: Bool,
                                    palette P: MacGlassPalette, action: @escaping () -> Void) -> some View {
        let travel: CGFloat = (enabled && pressed == .primaryCta) ? 1.3 : 0.0
        return glassControl(id: .primaryCta, rect: rect, disabled: !enabled, action: action) {
            ZStack {
                if needsSolidControls {
                    Capsule()
                        .fill(enabled
                              ? Color(red: 0.030, green: 0.195, blue: 0.505)
                              : (isDark ? Color(white: 0.22) : Color(white: 0.85)))
                        .overlay(Capsule().strokeBorder(Color.white.opacity(0.35), lineWidth: 1))
                }
                Text(title)
                    .font(.system(size: 15.5, weight: .semibold))
                    .foregroundStyle(enabled ? Color.white : P.textMuted)
                    .shadow(color: Color(red: 0.02, green: 0.09, blue: 0.22, opacity: enabled ? 0.45 : 0.0),
                            radius: 2, x: 0, y: 1)
            }
            .offset(y: travel)
        }
    }

    private func crystalToggleHitTarget(id: ControlID, rect: CGRect, isOn: Bool,
                                        label: String, action: @escaping () -> Void) -> some View {
        let knobR = (rect.height - 6) * 0.5
        let minX = knobR + 3
        let maxX = rect.width - knobR - 3
        let knobX = isOn ? maxX : minX

        return glassControl(id: id, rect: rect, action: action) {
            ZStack(alignment: .leading) {
                Color.clear
                crystalWaterDropKnob(radius: knobR, onDark: isDark, luminous: isOn)
                    .position(x: knobX, y: rect.height * 0.5)
                    .animation(reduceMotion ? nil : .spring(response: 0.24, dampingFraction: 0.82), value: isOn)
            }
            .frame(width: rect.width, height: rect.height)
        }
        .accessibilityLabel(label)
        .accessibilityValue(isOn ? "On" : "Off")
    }

    private func crystalWaterDropKnob(radius r: CGFloat, onDark: Bool, luminous: Bool) -> some View {
        ZStack {
            Circle()
                .fill(Color.black.opacity(onDark ? 0.44 : 0.22))
                .frame(width: r * 2, height: r * 2)
                .blur(radius: 2.2)
                .offset(x: 1.2, y: 2.2)

            Circle()
                .fill(
                    RadialGradient(
                        colors: [
                            Color.white.opacity(luminous ? 0.96 : (onDark ? 0.82 : 0.92)),
                            Color(red: 0.80, green: 0.97, blue: 1.0).opacity(luminous ? 0.62 : 0.48),
                            Color(red: 0.46, green: 0.88, blue: 1.0).opacity(luminous ? 0.42 : 0.30)
                        ],
                        center: UnitPoint(x: 0.34, y: 0.28),
                        startRadius: 0.5,
                        endRadius: r * 1.15
                    )
                )
                .frame(width: r * 2, height: r * 2)

            Circle()
                .strokeBorder(
                    LinearGradient(
                        colors: [.white.opacity(0.95), Color(red: 0.56, green: 0.95, blue: 1.0).opacity(0.75)],
                        startPoint: .topLeading,
                        endPoint: .bottomTrailing
                    ),
                    lineWidth: 1.15
                )
                .frame(width: r * 2, height: r * 2)

            Ellipse()
                .fill(Color.white.opacity(0.90))
                .frame(width: r * 0.66, height: r * 0.38)
                .offset(x: -r * 0.24, y: -r * 0.32)
        }
    }

    private func glassKeycapRow(parts: [String], palette P: MacGlassPalette, glowing: Bool) -> some View {
        HStack(spacing: 5) {
            ForEach(Array(parts.enumerated()), id: \.offset) { _, part in
                Text(part)
                    .font(.system(size: 11.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(P.textPrimary)
                    .opticalTextShadow(P)
                    .padding(.horizontal, part.count > 1 ? 8 : 7)
                    .frame(minWidth: 24, minHeight: 22)
                    .background(
                        RoundedRectangle(cornerRadius: 6.5, style: .continuous)
                            .fill(isDark ? Color.white.opacity(glowing ? 0.16 : 0.08)
                                         : Color.white.opacity(glowing ? 0.45 : 0.28))
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 6.5, style: .continuous)
                            .strokeBorder(
                                LinearGradient(
                                    colors: [
                                        .white.opacity(isDark ? 0.52 : 0.86),
                                        (glowing ? P.accentIcon : Color.white).opacity(isDark ? 0.26 : 0.36)
                                    ],
                                    startPoint: .topLeading,
                                    endPoint: .bottomTrailing
                                ),
                                lineWidth: 1
                            )
                    )
            }
        }
    }

    private func glassControl<Content: View>(
        id: ControlID,
        rect: CGRect,
        disabled: Bool = false,
        action: @escaping () -> Void,
        @ViewBuilder content: () -> Content
    ) -> some View {
        Button(action: action) {
            content()
                .frame(width: rect.width, height: rect.height)
                .contentShape(Rectangle())
        }
        .buttonStyle(LiquidGlassPressStyle { isPressed in
            if isPressed && !disabled {
                pressed = id
            } else if pressed == id {
                pressed = nil
            }
        })
        .disabled(disabled)
        .onHover { inside in
            if inside && !disabled {
                hovered = id
            } else if hovered == id {
                hovered = nil
            }
        }
        .frame(width: rect.width, height: rect.height)
        .position(x: rect.midX, y: rect.midY)
    }

    // MARK: - Build Metal Uniforms Matching Current UI Layout & Interaction States

    private func buildUniforms(layout L: MacGlassLayout) -> LiquidGlassUniforms {
        var u = LiquidGlassUniforms()
        u.windowMetrics = SIMD4(Float(L.size.width), Float(L.size.height), 2.0, 0.0)
        u.slabRect = LiquidGlassUniforms.rectVec(L.slabRect)
        u.slabParams = SIMD4(Float(L.slabRadius), Float(L.slabThickness), isDark ? 1.0 : 0.0, 0.0)

        func setRound(_ rect: CGRect, id: ControlID) -> SIMD4<Float> {
            guard rect.width > 2 && rect.height > 2 else { return .zero }
            let bits = (hovered == id ? 1 : 0) | (pressed == id ? 2 : 0)
            return SIMD4(Float(rect.midX), Float(rect.midY), Float(min(rect.width, rect.height) * 0.5), Float(bits))
        }
        u.roundBtns = (
            setRound(L.backButtonRect, id: .back),
            setRound(L.settingsButtonRect, id: .settings),
            setRound(L.closeButtonRect, id: .close)
        )

        func metaVec(radius: Float, id: ControlID?, accent: Bool = false) -> SIMD4<Float> {
            let h: Float = (id != nil && hovered == id) ? 1.0 : 0.0
            let p: Float = (id != nil && pressed == id) ? 1.0 : 0.0
            return SIMD4(radius, h, p, accent ? 1.0 : 0.0)
        }

        switch controller.display {
        case .ready:
            if controller.isShowingSettings && controller.canStart {
                u.glassCards = (
                    LiquidGlassUniforms.rectVec(L.lockCardRect),
                    LiquidGlassUniforms.rectVec(L.shortcutCardRect),
                    LiquidGlassUniforms.rectVec(L.autoStartCardRect),
                    .zero
                )
                u.glassCardMeta = (
                    metaVec(radius: 16, id: nil),
                    metaVec(radius: 16, id: nil),
                    metaVec(radius: 16, id: nil),
                    .zero
                )
                let rec = controller.isRecordingShortcut
                let canReset = controller.canResetShortcut && !rec
                u.extraPills = (
                    LiquidGlassUniforms.rectVec(L.shortcutWellRect),
                    LiquidGlassUniforms.rectVec(L.shortcutRecordRect),
                    LiquidGlassUniforms.rectVec(L.shortcutResetRect),
                    LiquidGlassUniforms.rectVec(L.loginSettingsPillRect),
                    .zero,
                    .zero
                )
                u.extraPillMeta = (
                    SIMD4(10, (hovered == .shortcutWell || rec) ? 1 : 0, pressed == .shortcutWell ? 1 : 0, rec ? 1 : 0),
                    SIMD4(10, (hovered == .shortcutChange || rec) ? 1 : 0, pressed == .shortcutChange ? 1 : 0, rec ? 1 : 0),
                    SIMD4(10, (canReset && hovered == .shortcutReset) ? 1 : 0, (canReset && pressed == .shortcutReset) ? 1 : 0, 0),
                    metaVec(radius: 8, id: .loginSettings),
                    .zero,
                    .zero
                )
                u.switches = (
                    LiquidGlassUniforms.rectVec(L.lockKeyboardSwitchRect),
                    LiquidGlassUniforms.rectVec(L.lockPointerSwitchRect),
                    LiquidGlassUniforms.rectVec(L.autoStartSwitchRect)
                )
                u.switchMeta = (
                    SIMD4(controller.targets.keyboard ? 1 : 0, controller.targets.keyboard ? 1 : 0, hovered == .kbSwitch ? 1 : 0, 0),
                    SIMD4(controller.targets.pointer ? 1 : 0, controller.targets.pointer ? 1 : 0, hovered == .ptrSwitch ? 1 : 0, 0),
                    SIMD4(controller.isLaunchAtLoginEnabled ? 1 : 0, controller.isLaunchAtLoginEnabled ? 1 : 0, hovered == .autoStartSwitch ? 1 : 0, 0)
                )
            } else if controller.notice?.showsPermissionControls == true {
                u.glassCards = (LiquidGlassUniforms.rectVec(L.permissionCardRect), .zero, .zero, .zero)
                u.glassCardMeta = (metaVec(radius: 26, id: nil, accent: true), .zero, .zero, .zero)
                u.extraPills = (
                    LiquidGlassUniforms.rectVec(L.permissionFinderPillRect),
                    LiquidGlassUniforms.rectVec(L.permissionCheckPillRect),
                    .zero, .zero, .zero, .zero
                )
                u.extraPillMeta = (
                    metaVec(radius: 10, id: .permissionFinder),
                    metaVec(radius: 10, id: .permissionCheck),
                    .zero, .zero, .zero, .zero
                )
                u.ctaRect = LiquidGlassUniforms.rectVec(L.primaryActionRect)
                u.ctaState = SIMD4(1, hovered == .primaryCta ? 1 : 0, pressed == .primaryCta ? 1 : 0, reduceMotion ? 1 : 0)
            } else {
                let cardTravel: CGFloat = (pressed == .summaryCard) ? 1.2 : 0.0
                let durRect = L.durationPillRect.offsetBy(dx: 0, dy: cardTravel)
                u.glassCards = (LiquidGlassUniforms.rectVec(L.lockSummaryRect), .zero, .zero, .zero)
                u.glassCardMeta = (metaVec(radius: 26, id: .summaryCard, accent: true), .zero, .zero, .zero)
                u.extraPills = (LiquidGlassUniforms.rectVec(durRect), .zero, .zero, .zero, .zero, .zero)
                u.extraPillMeta = (metaVec(radius: 11, id: nil), .zero, .zero, .zero, .zero, .zero)
                u.ctaRect = LiquidGlassUniforms.rectVec(L.primaryActionRect)
                u.ctaState = SIMD4(
                    controller.canStart ? 1 : 0,
                    hovered == .primaryCta ? 1 : 0,
                    pressed == .primaryCta ? 1 : 0,
                    reduceMotion ? 1 : 0
                )
            }

        case .preparing:
            let y0 = L.dialCenter.y - L.dialInnerRadius
            u.orbGeom = SIMD4(Float(L.dialCenter.x), Float(L.dialCenter.y), Float(L.dialOuterRadius), Float(L.dialInnerRadius))
            u.orbState = SIMD4(Float(y0), 1.0, 0.0, 0.0)
            u.ctaRect = LiquidGlassUniforms.rectVec(L.lockedActionRect)
            u.ctaState = SIMD4(1, hovered == .primaryCta ? 1 : 0, pressed == .primaryCta ? 1 : 0, reduceMotion ? 1 : 0)

        case let .locked(targets, _, seconds, holdProgress):
            let q = min(1.0, max(0.0, Double(seconds) / max(1.0, targets.duration)))
            let z = sphericalCapHeightFraction(q)
            let y0 = L.dialCenter.y + L.dialInnerRadius - 2.0 * L.dialInnerRadius * CGFloat(z)
            let urgencyTarget: Float = (seconds <= 10) ? 1.0 : 0.0
            u.orbGeom = SIMD4(Float(L.dialCenter.x), Float(L.dialCenter.y), Float(L.dialOuterRadius), Float(L.dialInnerRadius))
            u.orbState = SIMD4(Float(y0), Float(q), urgencyTarget, Float(min(1.0, max(0.0, holdProgress))))
            u.holdRect = LiquidGlassUniforms.rectVec(L.holdBarRect)
            u.ctaRect = LiquidGlassUniforms.rectVec(L.lockedActionRect)
            u.ctaState = SIMD4(1, hovered == .primaryCta ? 1 : 0, pressed == .primaryCta ? 1 : 0, reduceMotion ? 1 : 0)
        }

        return u
    }

    private func shortcutParts(for shortcut: CleaningShortcut) -> [String] {
        var parts = modifierParts(for: shortcut.flags)
        parts.append(CleaningShortcut.displayKeyName(for: shortcut.key))
        return parts
    }

    private func modifierParts(for flags: CGEventFlags) -> [String] {
        var parts: [String] = []
        if flags.contains(.maskControl) { parts.append("⌃") }
        if flags.contains(.maskAlternate) { parts.append("⌥") }
        if flags.contains(.maskShift) { parts.append("⇧") }
        if flags.contains(.maskCommand) { parts.append("⌘") }
        return parts
    }
}

private struct LiquidGlassPressStyle: ButtonStyle {
    let onPressedChange: (Bool) -> Void

    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .onChange(of: configuration.isPressed) { isPressed in
                onPressedChange(isPressed)
            }
    }
}

private extension View {
    func opticalTextShadow(_ palette: MacGlassPalette) -> some View {
        self.shadow(color: palette.textBackplateShadow, radius: palette.isDark ? 3.0 : 2.2, x: 0, y: palette.isDark ? 1.0 : 0.5)
    }
}

private struct ShortcutRecorderMonitor: NSViewRepresentable {
    @ObservedObject var controller: SessionController

    func makeCoordinator() -> Coordinator {
        Coordinator(controller: controller)
    }

    func makeNSView(context: Context) -> NSView {
        let view = NSView(frame: .zero)
        context.coordinator.updateMonitoring(active: controller.needsLocalRecordingMonitor)
        return view
    }

    func updateNSView(_ nsView: NSView, context: Context) {
        context.coordinator.controller = controller
        context.coordinator.updateMonitoring(active: controller.needsLocalRecordingMonitor)
    }

    static func dismantleNSView(_ nsView: NSView, coordinator: Coordinator) {
        coordinator.stop()
    }

    @MainActor
    final class Coordinator {
        var controller: SessionController
        private nonisolated(unsafe) var monitor: Any?

        init(controller: SessionController) {
            self.controller = controller
        }

        func updateMonitoring(active: Bool) {
            if active && monitor == nil {
                monitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .flagsChanged]) { [weak self] event in
                    guard let self, self.controller.needsLocalRecordingMonitor else { return event }
                    if event.type == .flagsChanged {
                        self.controller.updateRecordingModifiers(Self.cgFlags(from: event.modifierFlags))
                        return event
                    }
                    if event.keyCode == UInt16(kVK_Escape) {
                        self.controller.cancelShortcutRecording()
                        return nil
                    }
                    if event.isARepeat { return nil }
                    let cgFlags = Self.cgFlags(from: event.modifierFlags)
                    self.controller.updateRecordingModifiers(cgFlags)
                    _ = self.controller.handleRecordedKey(keyCode: CGKeyCode(event.keyCode), flags: cgFlags)
                    return nil
                }
            } else if !active {
                stop()
            }
        }

        func stop() {
            if let monitor {
                NSEvent.removeMonitor(monitor)
                self.monitor = nil
            }
        }

        private static func cgFlags(from flags: NSEvent.ModifierFlags) -> CGEventFlags {
            var out: CGEventFlags = []
            if flags.contains(.control) { out.insert(.maskControl) }
            if flags.contains(.option) { out.insert(.maskAlternate) }
            if flags.contains(.shift) { out.insert(.maskShift) }
            if flags.contains(.command) { out.insert(.maskCommand) }
            if flags.contains(.function) { out.insert(.maskSecondaryFn) }
            return out
        }

        deinit {
            if let monitor { NSEvent.removeMonitor(monitor) }
        }
    }
}
