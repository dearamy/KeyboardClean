import AppKit
import Carbon.HIToolbox
import SwiftUI

struct CleaningView: View {
    static let size = CGSize(width: 520, height: 480)
    static let cornerRadius: CGFloat = 28

    @MainActor private static let bundledAppIcon: NSImage? = Bundle.main
        .url(forResource: "AppIcon", withExtension: "icns")
        .flatMap(NSImage.init(contentsOf:))
    @MainActor private static let bundledLockedIcon: NSImage? = Bundle.main
        .url(forResource: "AppIconLocked", withExtension: "icns")
        .flatMap(NSImage.init(contentsOf:))

    @ObservedObject var controller: SessionController
    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    @State private var summaryHovered = false

    private var isDark: Bool { colorScheme == .dark }

    private var isLocked: Bool {
        if case .locked = controller.display { return true }
        return false
    }

    private var isShowingSettings: Bool {
        controller.display == .ready && controller.isShowingSettings && controller.canStart
    }

    private var showsCloseButton: Bool {
        if case let .locked(targets, _, _, _, _) = controller.display {
            return targets.allowsPointerUnlock
        }
        return true
    }

    private var viewTransitionID: String {
        switch controller.display {
        case .ready:
            if isShowingSettings { return "settings" }
            if controller.notice?.showsPermissionControls == true { return "permission" }
            return "ready"
        case .preparing:
            return "preparing"
        case .locked:
            return "locked"
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            headerBar
                .padding(.top, 18)
                .padding(.horizontal, 22)

            Group {
                switch controller.display {
                case .ready:
                    if isShowingSettings {
                        if controller.showingTrackpadSettings {
                            TrackpadSettingsView(controller: controller)
                        } else {
                            settingsContent
                        }
                    } else if controller.notice?.showsPermissionControls == true {
                        permissionContent
                    } else {
                        readyMainContent
                    }
                case .preparing:
                    preparingContent
                case let .locked(targets, shortcut, seconds, deadline, holdProgress):
                    lockedContent(
                        targets: targets,
                        shortcut: shortcut,
                        seconds: seconds,
                        deadline: deadline,
                        holdProgress: holdProgress
                    )
                }
            }
            .padding(.top, 16)
            .padding(.horizontal, 22)
            .padding(.bottom, 18)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        }
        .frame(width: Self.size.width, height: Self.size.height)
        .animation(reduceMotion ? nil : .smooth(duration: 0.24), value: viewTransitionID)
        .background(ShortcutRecorderMonitor(controller: controller))
    }

    // MARK: - Header

    private var headerTitle: String {
        if isShowingSettings { return "Settings" }
        switch controller.display {
        case .ready: return "KeyboardClean"
        case .preparing:
            return controller.activeTargets.includesKeyboard ? "Starting Keyboard Lock" : "Keyboard Not Locked"
        case .locked:
            return controller.activeTargets.includesKeyboard ? "Keyboard Locked" : "Keyboard Not Locked"
        }
    }

    private var headerBar: some View {
        HStack(spacing: 10) {
            if isShowingSettings {
                GlassCircleIconButton(
                    systemName: "chevron.left",
                    accessibilityLabel: "Back",
                    action: controller.closeSettings
                )
            } else {
                headerAppIcon
            }

            Text(headerTitle)
                .font(.system(size: 17, weight: .semibold, design: .rounded))
                .foregroundStyle(.primary)
                .lineLimit(1)
                .truncationMode(.tail)
                .accessibilityAddTraits(.isHeader)

            Spacer(minLength: 8)

            if isShowingSettings {
                Picker("Settings section", selection: $controller.showingTrackpadSettings) {
                    Text("General").tag(false)
                    Text("Trackpad").tag(true)
                }
                .labelsHidden()
                .pickerStyle(.segmented)
                .frame(width: 204)
                .disabled(controller.isRecordingShortcut)
            }
            headerTrailingControls
        }
        .frame(height: 32)
    }

    @ViewBuilder
    private var headerTrailingControls: some View {
        let showSettings = controller.display == .ready
            && !isShowingSettings
            && controller.notice?.showsPermissionControls != true

#if compiler(>=6.2)
        if #available(macOS 26.0, *) {
            GlassEffectContainer(spacing: 8) {
                HStack(spacing: 8) {
                    if showSettings {
                        GlassCircleIconButton(
                            systemName: "gearshape",
                            accessibilityLabel: "Settings",
                            disabled: !controller.canStart,
                            action: controller.openSettings
                        )
                    }
                    if showsCloseButton {
                        GlassCircleIconButton(
                            systemName: "xmark",
                            accessibilityLabel: "Close to Menu Bar",
                            action: controller.endFromWindow
                        )
                    }
                }
            }
        } else {
            HStack(spacing: 8) {
                if showSettings {
                    GlassCircleIconButton(
                        systemName: "gearshape",
                        accessibilityLabel: "Settings",
                        disabled: !controller.canStart,
                        action: controller.openSettings
                    )
                }
                if showsCloseButton {
                    GlassCircleIconButton(
                        systemName: "xmark",
                        accessibilityLabel: "Close to Menu Bar",
                        action: controller.endFromWindow
                    )
                }
            }
        }
#else
        HStack(spacing: 8) {
            if showSettings {
                GlassCircleIconButton(
                    systemName: "gearshape",
                    accessibilityLabel: "Settings",
                    disabled: !controller.canStart,
                    action: controller.openSettings
                )
            }
            if showsCloseButton {
                GlassCircleIconButton(
                    systemName: "xmark",
                    accessibilityLabel: "Close to Menu Bar",
                    action: controller.endFromWindow
                )
            }
        }
#endif
    }

    @ViewBuilder
    private var headerAppIcon: some View {
        let iconImg = isLocked ? Self.bundledLockedIcon : Self.bundledAppIcon
        if let iconImg {
            Image(nsImage: iconImg)
                .resizable()
                .interpolation(.high)
                .aspectRatio(contentMode: .fit)
                .frame(width: 30, height: 30)
                .clipShape(RoundedRectangle(cornerRadius: 7.5, style: .continuous))
                .accessibilityHidden(true)
        } else {
            Image(systemName: isLocked ? "lock.fill" : "keyboard")
                .font(.system(size: 16, weight: .semibold))
                .foregroundStyle(Color.accentColor)
                .frame(width: 30, height: 30)
                .accessibilityHidden(true)
        }
    }

    // MARK: - Ready Main View

    private var readyMainContent: some View {
        let durLabel = controller.targets.includesPointer ? "Auto-unlock 01:00" : "Auto-unlock 10:00"
        let statusLine: String = {
            if let notice = controller.notice { return notice.message }
            if let tb = controller.touchBarNotice { return tb }
            if let check = controller.permissionCheck { return check.summary }
            if !controller.shortcutAvailable { return "Shortcut is in use by another app. Change it in Settings." }
            if !controller.targets.includesKeyboard {
                return "Shortcut locks the keyboard too. Use Lock Pointer Only to keep typing."
            }
            return "Press \(controller.shortcut.label), then release all keys to start."
        }()
        let isWarn = (controller.notice != nil || controller.touchBarNotice != nil || !controller.shortcutAvailable)

        return VStack(alignment: .leading, spacing: 0) {
            Spacer(minLength: 10)

            Button(action: controller.openSettings) {
                VStack(alignment: .leading, spacing: 14) {
                    HStack(alignment: .center, spacing: 10) {
                        HStack(spacing: 8) {
                            if controller.targets.includesKeyboard {
                                Image(systemName: "keyboard")
                                    .font(.system(size: 16, weight: .medium))
                                    .foregroundStyle(Color.accentColor)
                            }
                            if controller.targets.includesPointer {
                                Image(systemName: "computermouse")
                                    .font(.system(size: 16, weight: .medium))
                                    .foregroundStyle(Color.accentColor)
                            }
                        }

                        Spacer(minLength: 8)

                        Text(durLabel)
                            .font(.system(size: 11.5, weight: .medium, design: .rounded).monospacedDigit())
                            .foregroundStyle(.secondary)
                            .padding(.horizontal, 10)
                            .padding(.vertical, 4)
                            .background(
                                Capsule()
                                    .fill(Color.primary.opacity(isDark ? 0.08 : 0.06))
                            )
                    }

                    VStack(alignment: .leading, spacing: 6) {
                        Text(controller.targets.title)
                            .font(.system(size: 16.5, weight: .semibold, design: .rounded))
                            .foregroundStyle(.primary)

                        Text(controller.targets.help)
                            .font(.system(size: 13, weight: .regular))
                            .foregroundStyle(controller.targets.includesKeyboard ? Color.secondary : Color.orange)
                            .lineLimit(2)
                            .fixedSize(horizontal: false, vertical: true)
                    }

                    Divider()
                        .opacity(isDark ? 0.25 : 0.35)

                    HStack(spacing: 4) {
                        Text("Customize what gets locked, shortcut, or startup")
                            .font(.system(size: 12.5, weight: .medium))
                            .foregroundStyle(.secondary)
                        Spacer(minLength: 4)
                        Image(systemName: "chevron.right")
                            .font(.system(size: 11, weight: .semibold))
                            .foregroundStyle(.tertiary)
                    }
                }
                .padding(.horizontal, 20)
                .padding(.vertical, 18)
                .frame(maxWidth: .infinity, alignment: .leading)
                .modifier(TranslucentCardModifier(cornerRadius: 20, hovered: summaryHovered))
            }
            .buttonStyle(.plain)
            .disabled(!controller.canStart)
            .onHover { inside in
                withAnimation(reduceMotion ? nil : .easeOut(duration: 0.16)) {
                    summaryHovered = inside && controller.canStart
                }
            }
            .accessibilityLabel("Lock Contents: \(controller.targets.title)")

            HStack(alignment: .center, spacing: 16) {
                GlassPillButton(
                    title: controller.targets.includesKeyboard ? "Start Cleaning" : "Lock Pointer Only",
                    prominent: true,
                    disabled: !controller.canStart,
                    action: controller.startCleaning
                )

                Text(statusLine)
                    .font(.system(size: 12.5, weight: .regular))
                    .foregroundStyle(isWarn ? Color.orange : Color.secondary)
                    .lineLimit(3)
                    .fixedSize(horizontal: false, vertical: true)
                    .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(.top, 20)

            Spacer(minLength: 16)

            HStack(spacing: 8) {
                Text("Shortcut")
                    .font(.system(size: 12, weight: .medium))
                    .foregroundStyle(.secondary)
                GlassKeycapRow(parts: shortcutParts(for: controller.shortcut), glowing: false)
                    .accessibilityLabel(controller.shortcut.spokenLabel)
                Spacer(minLength: 8)
                if controller.targets.includesKeyboard {
                    HStack(spacing: 4) {
                        Image(systemName: "touchid")
                            .font(.system(size: 11.5, weight: .medium))
                        Text("Touch ID can still lock your Mac")
                            .font(.system(size: 11.5, weight: .regular))
                    }
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                }
            }
        }
    }

    // MARK: - Permission Onboarding View

    private var permissionContent: some View {
        let isTap = (controller.notice == .tapUnavailable)

        return VStack(alignment: .leading, spacing: 0) {
            Spacer(minLength: 10)

            VStack(alignment: .leading, spacing: 12) {
                HStack(spacing: 8) {
                    Image(systemName: "hand.raised.circle.fill")
                        .font(.system(size: 18, weight: .semibold))
                        .foregroundStyle(Color.accentColor)
                    Text(isTap ? "Input Monitoring Needed" : "Accessibility Access Needed")
                        .font(.system(size: 16, weight: .semibold, design: .rounded))
                        .foregroundStyle(.primary)
                }

                if let msg = controller.notice?.message {
                    Text(msg)
                        .font(.system(size: 13, weight: .regular))
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }

                if let check = controller.permissionCheck {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(check.summary)
                            .font(.system(size: 12.5, weight: .semibold))
                            .foregroundStyle(.primary)
                        Text("Checked at \(check.checkedAt.formatted(.dateTime.hour().minute().second()))")
                            .font(.system(size: 11.5, weight: .regular))
                            .foregroundStyle(.secondary)
                    }
                    .padding(.top, 2)
                }
            }
            .padding(20)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(TranslucentCardModifier(cornerRadius: 20, hovered: false))

            GlassPillButton(
                title: isTap ? "Open Input Monitoring" : "Open Privacy & Security",
                prominent: true,
                action: isTap ? InputAccess.openInputMonitoringSettings : InputAccess.openAccessibilitySettings
            )
            .padding(.top, 20)

            Spacer(minLength: 16)

            HStack(spacing: 10) {
                GlassPillButton(
                    title: "Show App in Finder",
                    prominent: false,
                    compact: true,
                    action: InputAccess.revealApp
                )
                Spacer(minLength: 8)
                GlassPillButton(
                    title: "Check Again",
                    prominent: false,
                    compact: true,
                    action: controller.checkPermissionAgain
                )
            }
        }
    }

    // MARK: - Settings View

    private var settingsContent: some View {
        let kbBinding = Binding<Bool>(
            get: { controller.targets.keyboard },
            set: { controller.setLockKeyboard($0) }
        )
        let ptrBinding = Binding<Bool>(
            get: { controller.targets.pointer },
            set: { controller.setLockPointer($0) }
        )
        let autoStartBinding = Binding<Bool>(
            get: { controller.isLaunchAtLoginEnabled },
            set: { controller.setLaunchAtLogin($0) }
        )
        let scNote: String = {
            if let fb = controller.shortcutFeedback { return fb }
            if controller.isRecordingShortcut {
                return "Press ⌘ + another modifier + letter, number, or Space (Esc to cancel)."
            }
            if !controller.shortcutAvailable {
                return "Current shortcut is in use by another app."
            }
            return "Shortcut always locks keyboard · Hold 2s to unlock."
        }()
        let scWarn = controller.shortcutFeedbackIsError || !controller.shortcutAvailable
        let canReset = controller.canResetShortcut && !controller.isRecordingShortcut

        let loginSub = controller.loginFeedback ?? "Keep the shortcut available automatically after signing in"

        return VStack(spacing: 10) {
            // Card 1: What to Lock
            VStack(alignment: .leading, spacing: 10) {
                Text("What to Lock")
                    .font(.system(size: 13.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(.primary)

                HStack(alignment: .center, spacing: 12) {
                    VStack(alignment: .leading, spacing: 1.5) {
                        Text(controller.hasTouchBarDisplay ? "Keyboard (includes Touch Bar)" : "Keyboard")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(.primary)
                        Text("Blocks typing, modifiers, and media keys")
                            .font(.system(size: 11.5, weight: .regular))
                            .foregroundStyle(.secondary)
                    }
                    Spacer(minLength: 8)
                    Toggle("Lock Keyboard", isOn: kbBinding)
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.small)
                }

                HStack(alignment: .center, spacing: 12) {
                    VStack(alignment: .leading, spacing: 1.5) {
                        Text("Trackpad & Mouse")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(.primary)
                        Text("Blocks pointer clicks, movement, scrolling, and gestures")
                            .font(.system(size: 11.5, weight: .regular))
                            .foregroundStyle(.secondary)
                    }
                    Spacer(minLength: 8)
                    Toggle("Lock Trackpad and Mouse", isOn: ptrBinding)
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.small)
                }

                Text(controller.lockGuardNotice ? "At least one item must stay selected."
                     : controller.targets.includesKeyboard ? controller.targets.help
                     : "Button locks pointer only. Shortcut also locks keyboard.")
                    .font(.system(size: 11.5, weight: .regular))
                    .foregroundStyle(controller.lockGuardNotice || !controller.targets.includesKeyboard ? Color.orange : Color.secondary)
                    .lineLimit(1)
                    .truncationMode(.tail)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(TranslucentCardModifier(cornerRadius: 16, hovered: false))

            // Card 2: Lock & Unlock Shortcut
            VStack(alignment: .leading, spacing: 9) {
                Text("Lock & Unlock Shortcut")
                    .font(.system(size: 13.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(.primary)

                HStack(spacing: 8) {
                    Button {
                        if controller.isRecordingShortcut {
                            controller.cancelShortcutRecording()
                        } else {
                            controller.beginShortcutRecording()
                        }
                    } label: {
                        HStack(spacing: 6) {
                            if controller.isRecordingShortcut {
                                let mods = modifierParts(for: controller.recordingModifiers)
                                if mods.isEmpty {
                                    Text("Press shortcut…")
                                        .font(.system(size: 12.5, weight: .medium))
                                        .foregroundStyle(.secondary)
                                } else {
                                    GlassKeycapRow(parts: mods, glowing: true)
                                    Text("+ …")
                                        .font(.system(size: 12.5, weight: .semibold))
                                        .foregroundStyle(Color.accentColor)
                                }
                            } else {
                                GlassKeycapRow(parts: shortcutParts(for: controller.shortcut), glowing: false)
                            }
                            Spacer(minLength: 0)
                        }
                        .padding(.horizontal, 10)
                        .frame(height: 32)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(
                            RoundedRectangle(cornerRadius: 10, style: .continuous)
                                .fill(controller.isRecordingShortcut
                                      ? Color.accentColor.opacity(isDark ? 0.16 : 0.10)
                                      : Color.primary.opacity(isDark ? 0.06 : 0.045))
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 10, style: .continuous)
                                .strokeBorder(
                                    controller.isRecordingShortcut
                                        ? Color.accentColor.opacity(0.65)
                                        : Color.primary.opacity(isDark ? 0.12 : 0.10),
                                    lineWidth: 1
                                )
                        )
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel(controller.shortcut.spokenLabel)

                    GlassPillButton(
                        title: controller.isRecordingShortcut ? "Cancel" : "Change",
                        prominent: false,
                        compact: true
                    ) {
                        if controller.isRecordingShortcut {
                            controller.cancelShortcutRecording()
                        } else {
                            controller.beginShortcutRecording()
                        }
                    }

                    GlassPillButton(
                        title: "Reset",
                        prominent: false,
                        compact: true,
                        disabled: !canReset,
                        action: controller.resetShortcutToDefault
                    )
                }

                Text(scNote)
                    .font(.system(size: 11.5, weight: .regular))
                    .foregroundStyle(scWarn ? Color.orange : Color.secondary)
                    .lineLimit(1)
                    .truncationMode(.tail)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(TranslucentCardModifier(cornerRadius: 16, hovered: false))

            // Card 3: Launch at Login
            VStack(alignment: .leading, spacing: 9) {
                HStack(alignment: .center, spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text("Launch at Login")
                            .font(.system(size: 13.5, weight: .semibold, design: .rounded))
                            .foregroundStyle(.primary)
                        if controller.needsLoginItemsApproval {
                            Button("Allow KeyboardClean in Login Items Settings",
                                   action: controller.openLoginItemsSettings)
                                .buttonStyle(.link)
                                .font(.system(size: 11.5))
                        } else {
                            Text(loginSub)
                                .font(.system(size: 11.5, weight: .regular))
                                .foregroundStyle(controller.loginFeedback != nil ? Color.orange : Color.secondary)
                                .lineLimit(1)
                                .truncationMode(.tail)
                        }
                    }
                    Spacer(minLength: 8)
                    Toggle("Launch at Login", isOn: autoStartBinding)
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.small)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(TranslucentCardModifier(cornerRadius: 16, hovered: false))
        }
    }

    // MARK: - Preparing View

    private var preparingContent: some View {
        VStack(spacing: 0) {
            if !controller.activeTargets.includesKeyboard {
                pointerOnlyWarning
                    .padding(.bottom, 8)
            }
            Spacer(minLength: 8)

            FluidCountdownOrb(
                mode: .preparing,
                reduceMotion: reduceMotion,
                reduceTransparency: reduceTransparency
            )

            Text(controller.activeTargets.includesPointer
                 ? "Release \(controller.shortcut.label) and any held pointer buttons to start cleaning."
                 : "Release \(controller.shortcut.label) to start cleaning.")
                .font(.system(size: 12.5, weight: .medium))
                .foregroundStyle(.secondary)
                .multilineTextAlignment(.center)
                .padding(.top, 20)

            Spacer(minLength: 14)

            GlassPillButton(
                title: "Cancel",
                prominent: false,
                action: controller.endFromWindow
            )
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    // MARK: - Locked Countdown View

    private func lockedContent(
        targets: LockTargets,
        shortcut: CleaningShortcut,
        seconds: Int,
        deadline: TimeInterval,
        holdProgress: Double
    ) -> some View {
        let isHolding = holdProgress > 0.005
        let subtitle: String = {
            switch (targets.includesKeyboard, targets.includesPointer) {
            case (true, true): return "Keyboard & Pointer"
            case (true, false): return "Keyboard Locked"
            case (false, true): return "Pointer Only"
            case (false, false): return "Locked"
            }
        }()

        return VStack(spacing: 0) {
            if !targets.includesKeyboard {
                pointerOnlyWarning
                    .padding(.bottom, 8)
            }
            if let tbWarning = controller.touchBarNotice {
                HStack(spacing: 5) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .font(.system(size: 11, weight: .semibold))
                    Text(tbWarning)
                        .font(.system(size: 11.5, weight: .medium))
                        .lineLimit(1)
                        .truncationMode(.tail)
                }
                .foregroundStyle(Color.orange)
                .padding(.horizontal, 10)
                .padding(.vertical, 4)
                .background(Capsule().fill(Color.orange.opacity(isDark ? 0.16 : 0.12)))
                .padding(.bottom, 8)
            }

            Spacer(minLength: 4)

            FluidCountdownOrb(
                mode: .locked(
                    seconds: seconds,
                    deadline: deadline,
                    duration: targets.duration,
                    subtitle: subtitle
                ),
                reduceMotion: reduceMotion,
                reduceTransparency: reduceTransparency
            )
            .accessibilityLabel("\(seconds) seconds remaining")

            Spacer(minLength: 14)

            // Hold-to-unlock prompt + smooth progress track
            VStack(spacing: 8) {
                Group {
                    if isHolding {
                        Text("Keep holding \(shortcut.label)…")
                            .font(.system(size: 12.5, weight: .semibold))
                            .foregroundStyle(.primary)
                    } else {
                        HStack(spacing: 8) {
                            Text("Hold 2s to unlock")
                                .font(.system(size: 12.5, weight: .medium))
                                .foregroundStyle(.secondary)
                            GlassKeycapRow(parts: shortcutParts(for: shortcut), glowing: false)
                                .accessibilityLabel(shortcut.spokenLabel)
                        }
                    }
                }
                .frame(height: 22)

                HoldProgressBar(progress: holdProgress, isDark: isDark, reduceMotion: reduceMotion)
                    .frame(width: 220, height: 5)
            }

            if targets.allowsPointerUnlock {
                GlassPillButton(
                    title: "End Cleaning",
                    prominent: false,
                    action: controller.endFromWindow
                )
                .padding(.top, 16)
            }

            Text(targets.includesKeyboard
                 ? "Touch ID, power, and direct-hardware voice shortcuts may still respond."
                 : "Trackpad & mouse paused · Keyboard stays active")
                .font(.system(size: 11.5, weight: .regular))
                .foregroundStyle(targets.includesKeyboard ? Color.secondary : Color.orange)
                .multilineTextAlignment(.center)
                .fixedSize(horizontal: false, vertical: true)
                .padding(.top, 12)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }

    private var pointerOnlyWarning: some View {
        Label("Keyboard NOT locked — do not wipe keys", systemImage: "exclamationmark.triangle.fill")
            .font(.system(size: 13, weight: .semibold))
            .foregroundStyle(Color.orange)
            .multilineTextAlignment(.center)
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

// MARK: - Fluid Native Liquid Glass Countdown Orb

private struct FluidCountdownOrb: View {
    enum Mode {
        case preparing
        case locked(seconds: Int, deadline: TimeInterval, duration: TimeInterval, subtitle: String)
    }

    let mode: Mode
    let reduceMotion: Bool
    let reduceTransparency: Bool

    @Environment(\.colorScheme) private var colorScheme
    private var isDark: Bool { colorScheme == .dark }
    private let diameter: CGFloat = 224

    var body: some View {
        TimelineView(.animation(paused: reduceMotion)) { timeline in
            let t = timeline.date.timeIntervalSinceReferenceDate
            orbBody(at: t)
        }
        .frame(width: diameter, height: diameter)
    }

    @ViewBuilder
    private func orbBody(at time: TimeInterval) -> some View {
        switch mode {
        case .preparing:
            let pulse = reduceMotion ? 0.5 : (0.5 + 0.5 * sin(time * 2.4))
            ZStack {
                orbGlassSurface(urgency: 0, time: time, breathing: 0.14 + 0.08 * pulse)

                Circle()
                    .stroke(Color.primary.opacity(isDark ? 0.10 : 0.08), lineWidth: 4.5)
                    .padding(7)

                Circle()
                    .stroke(
                        AngularGradient(
                            colors: [
                                Color.cyan.opacity(0.65),
                                Color.blue.opacity(0.35),
                                Color.cyan.opacity(0.65)
                            ],
                            center: .center
                        ),
                        lineWidth: 4.5
                    )
                    .padding(7)
                    .opacity(0.45 + 0.35 * pulse)

                VStack(spacing: 4) {
                    Text("Release Keys")
                        .font(.system(size: 22, weight: .semibold, design: .rounded))
                        .foregroundStyle(.primary)
                    Text("Preparing lock…")
                        .font(.system(size: 12, weight: .medium))
                        .foregroundStyle(.secondary)
                }
            }

        case let .locked(seconds, deadline, duration, subtitle):
            let liveRemaining = reduceMotion
                ? Double(seconds)
                : max(0, deadline - ProcessInfo.processInfo.systemUptime)
            let fraction = min(1.0, max(0.0, liveRemaining / max(1.0, duration)))
            // Smooth urgency ramp between 10.5s and 9.0s (no jarring instant color flash)
            let urgency = min(1.0, max(0.0, (10.5 - liveRemaining) / 1.5))
            let digitsText = String(format: "%d:%02d", seconds / 60, seconds % 60)

            let primaryAccent = blendColor(
                from: (0.14, 0.78, 0.98),
                to: (1.00, 0.62, 0.18),
                t: urgency
            )
            let secondaryAccent = blendColor(
                from: (0.16, 0.48, 0.98),
                to: (0.96, 0.30, 0.36),
                t: urgency
            )

            ZStack {
                orbGlassSurface(urgency: urgency, time: time, breathing: 0.16)

                // Recessed hairline track
                Circle()
                    .stroke(Color.primary.opacity(isDark ? 0.11 : 0.08), lineWidth: 5)
                    .padding(7)

                // Soft luminous halo behind active progress arc
                Circle()
                    .trim(from: 0, to: fraction)
                    .stroke(
                        LinearGradient(
                            colors: [primaryAccent, secondaryAccent],
                            startPoint: .topLeading,
                            endPoint: .bottomTrailing
                        ),
                        style: StrokeStyle(lineWidth: 9, lineCap: .round)
                    )
                    .rotationEffect(.degrees(-90))
                    .padding(7)
                    .blur(radius: 7)
                    .opacity(isDark ? 0.38 : 0.24)

                // Crisp continuous 60/120Hz progress ring
                Circle()
                    .trim(from: 0, to: fraction)
                    .stroke(
                        LinearGradient(
                            colors: [primaryAccent, secondaryAccent],
                            startPoint: .topLeading,
                            endPoint: .bottomTrailing
                        ),
                        style: StrokeStyle(lineWidth: 5, lineCap: .round)
                    )
                    .rotationEffect(.degrees(-90))
                    .padding(7)

                // Smooth leading-edge luminous droplet bead
                if fraction > 0.008 && fraction < 0.998 {
                    let ringRadius = (diameter - 14) * 0.5
                    let angle = (fraction * 2.0 * .pi) - (.pi * 0.5)
                    Circle()
                        .fill(Color.white)
                        .frame(width: 6.5, height: 6.5)
                        .shadow(color: primaryAccent.opacity(0.85), radius: 5)
                        .offset(
                            x: cos(angle) * ringRadius,
                            y: sin(angle) * ringRadius
                        )
                }

                // Rock-steady monospaced rolling countdown digits (never flickers or shifts!)
                VStack(spacing: 4) {
                    countdownLabel(digitsText: digitsText, seconds: seconds)

                    Text(subtitle)
                        .font(.system(size: 11.5, weight: .medium, design: .rounded))
                        .foregroundStyle(.secondary)
                }
            }
        }
    }

    @ViewBuilder
    private func countdownLabel(digitsText: String, seconds: Int) -> some View {
        let base = Text(digitsText)
            .font(.system(size: 56, weight: .light, design: .rounded).monospacedDigit())
            .foregroundStyle(.primary)
            .lineLimit(1)
            .minimumScaleFactor(0.75)

        if #available(macOS 14.0, *) {
            base
                .contentTransition(.numericText(countsDown: true))
                .animation(reduceMotion ? nil : .smooth(duration: 0.28), value: seconds)
        } else {
            base
        }
    }

    @ViewBuilder
    private func orbGlassSurface(urgency: Double, time: TimeInterval, breathing: Double) -> some View {
        let driftAngle = reduceMotion ? 0.0 : time * 0.42
        let glow1 = blendColor(from: (0.20, 0.82, 1.00), to: (1.00, 0.68, 0.24), t: urgency)
        let glow2 = blendColor(from: (0.26, 0.46, 1.00), to: (0.98, 0.34, 0.40), t: urgency)

        let ambientLayer = ZStack {
            Circle()
                .fill(glow1.opacity(breathing * (isDark ? 1.15 : 0.85)))
                .frame(width: diameter * 0.72, height: diameter * 0.72)
                .offset(
                    x: cos(driftAngle) * 26,
                    y: sin(driftAngle) * 24 - 10
                )
                .blur(radius: 38)

            Circle()
                .fill(glow2.opacity(breathing * (isDark ? 0.95 : 0.65)))
                .frame(width: diameter * 0.64, height: diameter * 0.64)
                .offset(
                    x: -cos(driftAngle * 0.85) * 24,
                    y: -sin(driftAngle * 0.85) * 22 + 16
                )
                .blur(radius: 42)
        }
        .clipShape(Circle())

#if compiler(>=6.2)
        if #available(macOS 26.0, *), !reduceTransparency {
            ambientLayer
                .frame(width: diameter, height: diameter)
                .glassEffect(.clear, in: .circle)
        } else {
            fallbackOrbSurface(ambientLayer: ambientLayer)
        }
#else
        fallbackOrbSurface(ambientLayer: ambientLayer)
#endif
    }

    @ViewBuilder
    private func fallbackOrbSurface<Content: View>(ambientLayer: Content) -> some View {
        ZStack {
            Circle()
                .fill(reduceTransparency
                      ? AnyShapeStyle(Color(nsColor: .controlBackgroundColor))
                      : AnyShapeStyle(.ultraThinMaterial))
            ambientLayer
            Circle()
                .strokeBorder(
                    LinearGradient(
                        colors: [
                            Color.white.opacity(isDark ? 0.32 : 0.75),
                            Color.white.opacity(isDark ? 0.08 : 0.20)
                        ],
                        startPoint: .topLeading,
                        endPoint: .bottomTrailing
                    ),
                    lineWidth: 1
                )
        }
    }

    private func blendColor(
        from a: (Double, Double, Double),
        to b: (Double, Double, Double),
        t: Double
    ) -> Color {
        let clamped = min(1, max(0, t))
        return Color(
            red: a.0 + (b.0 - a.0) * clamped,
            green: a.1 + (b.1 - a.1) * clamped,
            blue: a.2 + (b.2 - a.2) * clamped
        )
    }
}

// MARK: - Reusable Native Liquid Glass Controls

private struct HoldProgressBar: View {
    let progress: Double
    let isDark: Bool
    let reduceMotion: Bool

    var body: some View {
        GeometryReader { geo in
            let clamped = min(1, max(0, progress))
            ZStack(alignment: .leading) {
                Capsule()
                    .fill(Color.primary.opacity(isDark ? 0.12 : 0.09))

                if clamped > 0.002 {
                    Capsule()
                        .fill(
                            LinearGradient(
                                colors: [Color.mint, Color.cyan],
                                startPoint: .leading,
                                endPoint: .trailing
                            )
                        )
                        .frame(width: max(geo.size.height, geo.size.width * clamped))
                        .animation(reduceMotion ? nil : .linear(duration: 0.06), value: clamped)
                }
            }
        }
    }
}

private struct TrackpadSettingsView: View {
    @ObservedObject var controller: SessionController
    @State private var editingWindow: Double?
    @State private var progress = 0.0
    @GestureState private var dragging = false
    @State private var didDrop = false

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            VStack(alignment: .leading, spacing: 12) {
                Toggle("Three-Finger Middle Click", isOn: Binding(
                    get: { controller.threeFingerMiddleClick }, set: controller.setMiddleClick
                ))
                if controller.middleClickUnavailable { permissionLink }
                Divider()
                Toggle("Double-Tap Drag", isOn: Binding(
                    get: { controller.tapDragEnabled }, set: controller.setTapDrag
                ))
                Text("Tap once, then touch again and slide with one finger. Lift to drop immediately.")
                    .font(.system(size: 12))
                    .foregroundStyle(.secondary)
                    .fixedSize(horizontal: false, vertical: true)
                if let issue = controller.tapDragIssue {
                    switch issue {
                    case .systemDragging:
                        Button("Paused. Turn off “Use trackpad for dragging” in Trackpad Options.") {
                            InputAccess.openTrackpadSettings(dragging: true)
                        }
                    case .tapToClickOff:
                        Button("Paused. Turn on “Tap to click” in Trackpad settings.") {
                            InputAccess.openTrackpadSettings(dragging: false)
                        }
                    case .access:
                        if !controller.middleClickUnavailable { permissionLink }
                    }
                }
                let value = editingWindow ?? Double(controller.tapDragWindow.milliseconds)
                HStack(spacing: 12) {
                    Text("Second tap window")
                    Slider(value: Binding(get: { value }, set: { editingWindow = $0 }),
                           in: 100...300, step: 10, onEditingChanged: { editing in
                        if !editing, let editingWindow {
                            controller.setTapDragWindow(Int(editingWindow))
                            self.editingWindow = nil
                        }
                    })
                    .accessibilityLabel("Second tap window in milliseconds")
                    Text("\(Int(value)) ms")
                        .monospacedDigit()
                        .frame(width: 54, alignment: .trailing)
                }
                .font(.system(size: 12))
                .disabled(!controller.tapDragEnabled)
                Text("Shorter intervals make single taps feel faster. Default is 150 ms.")
                    .font(.system(size: 11.5))
                    .foregroundStyle(.secondary)
            }
            .buttonStyle(.link)
            .toggleStyle(.switch)
            .controlSize(.small)
            .font(.system(size: 13.5, weight: .semibold, design: .rounded))
            .padding(16)
            .modifier(TranslucentCardModifier(cornerRadius: 16, hovered: false))
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Text("Try dragging here")
                    Spacer()
                    Text(dragging ? "Dragging…" : didDrop ? "Released" : "Slide the handle")
                        .foregroundStyle(dragging || didDrop ? Color.accentColor : Color.secondary)
                }
                .font(.system(size: 13, weight: .medium))
                GeometryReader { geometry in
                    let travel = max(1, geometry.size.width - 48)
                    Capsule().fill(Color.primary.opacity(0.06))
                        .overlay(alignment: .leading) {
                            Image(systemName: "arrow.left.and.right")
                                .foregroundStyle(.white)
                                .frame(width: 44, height: 28)
                                .background(Color.accentColor, in: Capsule())
                                .offset(x: 2 + progress * travel)
                        }
                        .contentShape(Capsule())
                        .gesture(DragGesture(minimumDistance: 2)
                            .updating($dragging) { _, state, _ in state = true }
                            .onChanged { value in
                                progress = min(1, max(0, (value.location.x - 24) / travel))
                                didDrop = false
                            }
                            .onEnded { _ in didDrop = true })
                        .accessibilityElement()
                        .accessibilityLabel("Test drag")
                }
                .frame(height: 32)
            }
            .padding(16)
            .modifier(TranslucentCardModifier(cornerRadius: 16, hovered: false))
            Text("Both gestures pause during cleaning and shortcut recording.")
                .font(.system(size: 11.5))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 6)
        }
    }

    private var permissionLink: some View {
        Button("Unavailable. Check input permissions and reopen the app.") {
            if InputAccess.canControlInput {
                InputAccess.openInputMonitoringSettings()
            } else {
                InputAccess.openAccessibilitySettings()
            }
        }
    }
}

private struct TranslucentCardModifier: ViewModifier {
    let cornerRadius: CGFloat
    let hovered: Bool

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    func body(content: Content) -> some View {
        let isDark = colorScheme == .dark
        let shape = RoundedRectangle(cornerRadius: cornerRadius, style: .continuous)

        if reduceTransparency {
            content
                .background(shape.fill(Color(nsColor: .controlBackgroundColor)))
                .overlay(shape.strokeBorder(Color.primary.opacity(0.16), lineWidth: 1))
        } else {
            let fillOpacity: Double = isDark
                ? (hovered ? 0.11 : 0.065)
                : (hovered ? 0.38 : 0.24)
            content
                .background(shape.fill(Color.white.opacity(fillOpacity)))
                .overlay(
                    shape.strokeBorder(
                        LinearGradient(
                            colors: [
                                Color.white.opacity(isDark ? (hovered ? 0.28 : 0.20) : (hovered ? 0.78 : 0.62)),
                                Color.white.opacity(isDark ? 0.05 : 0.18)
                            ],
                            startPoint: .topLeading,
                            endPoint: .bottomTrailing
                        ),
                        lineWidth: 0.75
                    )
                )
        }
    }
}

private struct GlassCircleIconButton: View {
    let systemName: String
    let accessibilityLabel: String
    var disabled: Bool = false
    let action: () -> Void

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency
    @State private var hovered = false

    var body: some View {
        Button(action: action) {
            Image(systemName: systemName)
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(disabled ? AnyShapeStyle(.tertiary) : AnyShapeStyle(.primary))
                .frame(width: 30, height: 30)
                .contentShape(Circle())
                .modifier(InteractiveGlassCircleModifier(hovered: hovered && !disabled))
        }
        .buttonStyle(.plain)
        .disabled(disabled)
        .onHover { hovered = $0 }
        .accessibilityLabel(accessibilityLabel)
    }
}

private struct InteractiveGlassCircleModifier: ViewModifier {
    let hovered: Bool
    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    func body(content: Content) -> some View {
#if compiler(>=6.2)
        if #available(macOS 26.0, *), !reduceTransparency {
            content
                .glassEffect(.regular.interactive(), in: .circle)
        } else {
            fallbackBody(content)
        }
#else
        fallbackBody(content)
#endif
    }

    @ViewBuilder
    private func fallbackBody(_ content: Content) -> some View {
        let isDark = colorScheme == .dark
        content
            .background(
                Circle()
                    .fill(reduceTransparency
                          ? Color(nsColor: .controlBackgroundColor)
                          : Color.primary.opacity(hovered ? (isDark ? 0.16 : 0.12) : (isDark ? 0.08 : 0.06)))
            )
            .overlay(
                Circle()
                    .strokeBorder(Color.primary.opacity(isDark ? 0.16 : 0.12), lineWidth: 0.75)
            )
    }
}

private struct GlassPillButton: View {
    let title: String
    let prominent: Bool
    var compact: Bool = false
    var disabled: Bool = false
    let action: () -> Void

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency
    @State private var hovered = false

    var body: some View {
        Button(action: action) {
            Text(title)
                .font(.system(size: compact ? 12.5 : 14, weight: .semibold, design: .rounded))
                .foregroundStyle(labelStyle)
                .padding(.horizontal, compact ? 13 : 22)
                .frame(height: compact ? 30 : 42)
                .contentShape(Capsule())
                .modifier(InteractiveGlassPillModifier(
                    prominent: prominent,
                    hovered: hovered && !disabled,
                    disabled: disabled
                ))
        }
        .buttonStyle(.plain)
        .disabled(disabled)
        .onHover { hovered = $0 }
    }

    private var labelStyle: AnyShapeStyle {
        if disabled { return AnyShapeStyle(.tertiary) }
        if prominent { return AnyShapeStyle(Color.white) }
        return AnyShapeStyle(.primary)
    }
}

private struct InteractiveGlassPillModifier: ViewModifier {
    let prominent: Bool
    let hovered: Bool
    let disabled: Bool

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    func body(content: Content) -> some View {
#if compiler(>=6.2)
        if #available(macOS 26.0, *), !reduceTransparency {
            if prominent && !disabled {
                content
                    .glassEffect(.regular.tint(Color.accentColor).interactive(), in: .capsule)
            } else {
                content
                    .glassEffect(.regular.interactive(), in: .capsule)
            }
        } else {
            fallbackBody(content)
        }
#else
        fallbackBody(content)
#endif
    }

    @ViewBuilder
    private func fallbackBody(_ content: Content) -> some View {
        let isDark = colorScheme == .dark
        let fill: Color = {
            if prominent && !disabled {
                return hovered ? Color.accentColor.opacity(0.92) : Color.accentColor
            }
            if reduceTransparency {
                return Color(nsColor: .controlBackgroundColor)
            }
            return Color.primary.opacity(hovered ? (isDark ? 0.16 : 0.12) : (isDark ? 0.09 : 0.06))
        }()
        content
            .background(Capsule().fill(fill))
            .overlay(
                Capsule()
                    .strokeBorder(
                        prominent ? Color.white.opacity(0.28) : Color.primary.opacity(isDark ? 0.16 : 0.12),
                        lineWidth: 0.75
                    )
            )
    }
}

private struct GlassKeycapRow: View {
    let parts: [String]
    let glowing: Bool

    @Environment(\.colorScheme) private var colorScheme

    var body: some View {
        let isDark = colorScheme == .dark
        HStack(spacing: 4) {
            ForEach(Array(parts.enumerated()), id: \.offset) { _, part in
                Text(part)
                    .font(.system(size: 11.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(glowing ? Color.accentColor : Color.primary)
                    .padding(.horizontal, part.count > 1 ? 7 : 6)
                    .frame(minWidth: 22, minHeight: 20)
                    .background(
                        RoundedRectangle(cornerRadius: 6, style: .continuous)
                            .fill(glowing
                                  ? Color.accentColor.opacity(isDark ? 0.22 : 0.14)
                                  : Color.primary.opacity(isDark ? 0.10 : 0.065))
                    )
                    .overlay(
                        RoundedRectangle(cornerRadius: 6, style: .continuous)
                            .strokeBorder(
                                glowing
                                    ? Color.accentColor.opacity(0.45)
                                    : Color.primary.opacity(isDark ? 0.16 : 0.12),
                                lineWidth: 0.75
                            )
                    )
            }
        }
    }
}

// MARK: - Local Shortcut Recorder Monitor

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
