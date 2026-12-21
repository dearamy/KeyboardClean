import AppKit
import KeyboardCleanCore
import SwiftUI

// MARK: - Main Control Panel View

struct ScreenCareControlView: View {
    static let size = CGSize(width: 540, height: 540)
    static let cornerRadius: CGFloat = 28
    private static let displayPickerLabelWidth: CGFloat = 198
    // Leave room in the borderless menu for its native indicator.
    private static let displayPickerMenuWidth: CGFloat = 226
    private static let settingsCaptionHeight: CGFloat = 28

    static let supportURL = URL(string: "https://dearamy.github.io/KeyboardClean/screen-care-support.html")!
    static let privacyURL = URL(string: "https://dearamy.github.io/KeyboardClean/privacy.html")!

    @MainActor private static let bundledAppIcon: NSImage? = Bundle.main
        .url(forResource: "AppIcon", withExtension: "icns")
        .flatMap(NSImage.init(contentsOf:))

    @ObservedObject var controller: ScreenCareController
    let onCloseWindow: () -> Void

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    private var isDark: Bool { colorScheme == .dark }
    private var zh: Bool { controller.isChinese }

    var body: some View {
        VStack(spacing: 0) {
            headerBar
                .padding(.top, 18)
                .padding(.horizontal, 22)

            Group {
                if controller.isShowingSettings {
                    settingsContent
                } else {
                    mainContent
                }
            }
            .padding(.top, 14)
            .padding(.horizontal, 22)
            .padding(.bottom, 18)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
        }
        .frame(width: Self.size.width, height: Self.size.height)
        .animation(reduceMotion ? nil : .smooth(duration: 0.22), value: controller.isShowingSettings)
    }

    // MARK: - Header

    private var headerBar: some View {
        HStack(spacing: 10) {
            if controller.isShowingSettings {
                ScreenCareCircleButton(
                    systemName: "chevron.left",
                    accessibilityLabel: zh ? "返回" : "Back"
                ) {
                    controller.isShowingSettings = false
                }
            } else {
                headerIcon
            }

            VStack(alignment: .leading, spacing: 1) {
                Text(
                    controller.isShowingSettings
                        ? (zh ? "设置" : "Settings")
                        : (zh ? "擦键盘 · 屏幕清洁" : "KeyboardClean Screen Care")
                )
                .font(.system(size: 16.5, weight: .semibold, design: .rounded))
                .foregroundStyle(.primary)
                .lineLimit(1)
            }

            Spacer(minLength: 8)

            HStack(spacing: 8) {
                if !controller.isShowingSettings {
                    ScreenCareCircleButton(
                        systemName: "gearshape",
                        accessibilityLabel: zh ? "设置" : "Settings"
                    ) {
                        controller.refreshLoginStatus()
                        controller.isShowingSettings = true
                    }
                }
                ScreenCareCircleButton(
                    systemName: "xmark",
                    accessibilityLabel: zh ? "关闭窗口" : "Close Window",
                    action: onCloseWindow
                )
            }
        }
        .frame(height: 32)
    }

    @ViewBuilder
    private var headerIcon: some View {
        if let icon = Self.bundledAppIcon {
            Image(nsImage: icon)
                .resizable()
                .interpolation(.high)
                .aspectRatio(contentMode: .fit)
                .frame(width: 30, height: 30)
                .clipShape(RoundedRectangle(cornerRadius: 7.5, style: .continuous))
                .accessibilityHidden(true)
        } else {
            Image(systemName: "sparkles.rectangle.stack")
                .font(.system(size: 16, weight: .semibold))
                .foregroundStyle(Color.accentColor)
                .frame(width: 30, height: 30)
                .accessibilityHidden(true)
        }
    }

    // MARK: - Main Home View

    private var mainContent: some View {
        VStack(alignment: .leading, spacing: 12) {
            // Card 1: Inspection Surface Picker
            VStack(alignment: .leading, spacing: 10) {
                HStack {
                    Text(zh ? "清洁与检查遮罩" : "Cleaning & Inspection Surface")
                        .font(.system(size: 13.5, weight: .semibold, design: .rounded))
                        .foregroundStyle(.primary)
                    Spacer(minLength: 8)
                    Text(controller.selectedSurface.title(isChinese: zh))
                        .font(.system(size: 11.5, weight: .medium, design: .rounded))
                        .foregroundStyle(.secondary)
                }

                HStack(spacing: 9) {
                    ForEach(InspectionSurface.primarySurfaces) { surface in
                        surfaceTile(surface)
                    }
                }

                Text(controller.selectedSurface.summary(isChinese: zh))
                    .font(.system(size: 12, weight: .regular))
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 14)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(ScreenCareCardModifier(cornerRadius: 18))

            // Card 2: Target Displays + Timer Preset
            VStack(alignment: .leading, spacing: 12) {
                // Display Target Row
                HStack(spacing: 10) {
                    Label(zh ? "目标显示器" : "Displays", systemImage: "display")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(.primary)
                    Spacer(minLength: 8)
                    displayTargetPicker
                }
                .layoutProbe("home.displayRow")

                Divider()
                    .opacity(isDark ? 0.24 : 0.32)

                // Duration Preset Row
                VStack(alignment: .leading, spacing: 8) {
                    HStack {
                        Label(zh ? "清洁倒计时" : "Cleaning Timer", systemImage: "timer")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(.primary)
                        Spacer(minLength: 8)
                        Text(controller.selectedDuration.badgeLabel(isChinese: zh))
                            .font(.system(size: 11.5, weight: .medium, design: .rounded).monospacedDigit())
                            .foregroundStyle(.secondary)
                    }

                    HStack(spacing: 6) {
                        ForEach(CleaningDurationPreset.allCases) { preset in
                            let selected = controller.selectedDuration == preset
                            Button {
                                controller.selectDuration(preset)
                            } label: {
                                Text(preset.shortLabel(isChinese: zh))
                                    .font(.system(size: 12, weight: selected ? .semibold : .medium, design: .rounded))
                                    .foregroundStyle(selected ? Color.white : Color.primary)
                                    .frame(maxWidth: .infinity)
                                    .frame(height: 28)
                                    .background(
                                        Capsule().fill(
                                            selected
                                                ? Color.accentColor
                                                : Color.primary.opacity(isDark ? 0.08 : 0.06)
                                        )
                                    )
                            }
                            .buttonStyle(.plain)
                            .layoutProbe("home.timer.\(preset.rawValue)", value: selected ? "selected" : nil)
                        }
                    }
                }
                .layoutProbe("home.timerRow")
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 14)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(ScreenCareCardModifier(cornerRadius: 18))

            // Primary Action Row
            HStack(alignment: .center, spacing: 14) {
                ScreenCarePillButton(
                    title: zh ? "开始屏幕清洁" : "Start Screen Cleaning",
                    prominent: true,
                    sizingTitle: "Start Screen Cleaning"
                ) {
                    controller.startCleaning()
                }
                .layoutProbe("home.start")

                Text(primaryActionHintText)
                .font(.system(size: 12, weight: .regular))
                .foregroundStyle(.secondary)
                .lineLimit(3, reservesSpace: true)
                .fixedSize(horizontal: false, vertical: true)
                .frame(maxWidth: .infinity, alignment: .leading)
            }
            .padding(.top, 4)

            Spacer(minLength: 4)

            // Footer
            HStack(spacing: 8) {
                HStack(spacing: 5) {
                    Image(systemName: "lock.shield")
                        .font(.system(size: 11, weight: .medium))
                    Text(footerSummaryText)
                        .font(.system(size: 11.5, weight: .regular))
                }
                .foregroundStyle(.secondary)
                .lineLimit(1)

                Spacer(minLength: 8)

                HStack(spacing: 4) {
                    Text("Esc")
                        .font(.system(size: 11, weight: .semibold, design: .rounded))
                        .foregroundStyle(.primary)
                        .padding(.horizontal, 6)
                        .frame(minHeight: 20)
                        .background(
                            RoundedRectangle(cornerRadius: 5.5, style: .continuous)
                                .fill(Color.primary.opacity(isDark ? 0.11 : 0.07))
                        )
                        .overlay(
                            RoundedRectangle(cornerRadius: 5.5, style: .continuous)
                                .strokeBorder(Color.primary.opacity(isDark ? 0.16 : 0.12), lineWidth: 0.75)
                        )
                    Text(zh ? "随时退出" : "to exit anytime")
                        .font(.system(size: 11.5, weight: .regular))
                        .foregroundStyle(.secondary)
                }
            }
        }
    }

    private var primaryActionHintText: String {
        if controller.endOnAppSwitch {
            return zh
                ? "清洁期间忽略发给本应用的按键；按 Esc 或切换应用即刻结束。"
                : "Ignores typing sent to this app while active. Press Esc or switch apps anytime to exit."
        }
        return zh
            ? "清洁期间忽略发给本应用的按键；按 Esc 随时退出，切换应用时遮罩自动隐藏。"
            : "Ignores typing sent to this app while active. Press Esc anytime to exit; overlay hides when switching apps."
    }

    private var footerSummaryText: String {
        if controller.completedSessionsCount > 0 {
            return zh
                ? "纯离线运行 · 已完成 \(controller.completedSessionsCount) 次清洁"
                : "100% Offline · \(controller.completedSessionsCount) cleaning \(controller.completedSessionsCount == 1 ? "session" : "sessions")"
        }
        return zh ? "纯离线运行 · 不收集任何数据" : "100% Offline · No data collected"
    }

    private func surfaceTile(_ surface: InspectionSurface) -> some View {
        let selected = controller.selectedSurface == surface
        return Button {
            controller.selectSurface(surface)
        } label: {
            VStack(spacing: 6) {
                SurfaceSwatchView(surface: surface)
                    .frame(height: 44)
                    .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
                    .overlay(
                        RoundedRectangle(cornerRadius: 10, style: .continuous)
                            .strokeBorder(
                                selected ? Color.accentColor : Color.primary.opacity(isDark ? 0.22 : 0.14),
                                lineWidth: selected ? 2.2 : 0.75
                            )
                    )

                Text(surface.title(isChinese: zh))
                    .font(.system(size: 11.5, weight: selected ? .semibold : .medium, design: .rounded))
                    .foregroundStyle(selected ? Color.primary : Color.secondary)
                    .lineLimit(1)
            }
            .frame(maxWidth: .infinity)
        }
        .buttonStyle(.plain)
    }

    private var displayTargetPicker: some View {
        let allLabel = controller.displays.count > 1
            ? (zh ? "全部显示器 (\(controller.displays.count))" : "All Displays (\(controller.displays.count))")
            : (controller.displays.first?.name ?? (zh ? "当前显示器" : "Main Display"))

        return Menu {
            Button {
                controller.selectedDisplayTarget = .allDisplays
            } label: {
                if case .allDisplays = controller.selectedDisplayTarget {
                    Label(allLabel, systemImage: "checkmark")
                } else {
                    Text(allLabel)
                }
            }

            if controller.displays.count > 1 {
                Divider()
                ForEach(controller.displays) { display in
                    let title = "\(display.name) (\(display.resolutionText))"
                    Button {
                        controller.selectedDisplayTarget = .single(displayID: display.id)
                    } label: {
                        if case .single(let id) = controller.selectedDisplayTarget, id == display.id {
                            Label(title, systemImage: "checkmark")
                        } else {
                            Text(title)
                        }
                    }
                }
            }
        } label: {
            Text(" ")
                .font(.system(size: 12, weight: .medium))
                .frame(width: Self.displayPickerLabelWidth)
                .contentShape(Rectangle())
        }
        .menuStyle(.borderlessButton)
        .frame(width: Self.displayPickerMenuWidth, alignment: .trailing)
        .overlay(alignment: .leading) {
            // Keep the label's single-line layout in SwiftUI while Menu owns the indicator and interaction.
            Text(currentDisplayLabel)
                .font(.system(size: 12, weight: .medium))
                .foregroundStyle(.primary)
                .lineLimit(1)
                .truncationMode(.tail)
                .layoutProbe("home.displayText", value: currentDisplayLabel)
                .frame(width: Self.displayPickerLabelWidth, alignment: .trailing)
                .layoutProbe("home.displayLabel")
                .allowsHitTesting(false)
                .accessibilityHidden(true)
        }
        .padding(.horizontal, 10)
        .frame(height: 25)
        .background(
            RoundedRectangle(cornerRadius: 8, style: .continuous)
                .fill(Color.primary.opacity(isDark ? 0.09 : 0.06))
        )
        .overlay(
            RoundedRectangle(cornerRadius: 8, style: .continuous)
                .strokeBorder(Color.primary.opacity(isDark ? 0.14 : 0.10), lineWidth: 0.75)
        )
        .accessibilityLabel(zh ? "目标显示器" : "Displays")
        .accessibilityValue(currentDisplayLabel)
        .help(currentDisplayLabel)
        .layoutProbe("home.displayPicker", value: currentDisplayLabel)
    }

    private var currentDisplayLabel: String {
        switch controller.selectedDisplayTarget {
        case .allDisplays:
            if controller.displays.count > 1 {
                return zh ? "全部显示器 (\(controller.displays.count))" : "All Displays (\(controller.displays.count))"
            }
            return controller.displays.first?.name ?? (zh ? "主显示器" : "Main Display")
        case .single(let id):
            return controller.displays.first(where: { $0.id == id })?.name
                ?? (zh ? "主显示器" : "Main Display")
        }
    }

    // MARK: - Settings View

    private var settingsContent: some View {
        let keyGuardBinding = Binding<Bool>(
            get: { controller.foregroundKeyGuardEnabled },
            set: { controller.setForegroundKeyGuard($0) }
        )
        let switchExitBinding = Binding<Bool>(
            get: { controller.endOnAppSwitch },
            set: { controller.setEndOnAppSwitch($0) }
        )
        let loginBinding = Binding<Bool>(
            get: { controller.isLaunchAtLoginEnabled },
            set: { controller.setLaunchAtLogin($0) }
        )

        return VStack(spacing: 11) {
            // Card 1: Cleaning Behavior
            VStack(alignment: .leading, spacing: 10) {
                Text(zh ? "清洁行为" : "Cleaning Behavior")
                    .font(.system(size: 13.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(.primary)

                HStack(alignment: .center, spacing: 12) {
                    VStack(alignment: .leading, spacing: 1.5) {
                        Text(zh ? "前台本地防误触" : "Foreground Key Guard")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(.primary)
                        settingsCaption(
                            zh
                                ? "清洁界面位于前台时忽略普通按键，避免误触提示音（不拦截系统快捷键与其他应用）"
                                : "Quietly ignores typing sent to this app while cleaning (does not block system shortcuts or other apps)",
                            anchor: "settings.keyGuardCaption"
                        )
                    }
                    Spacer(minLength: 8)
                    Toggle("Foreground Key Guard", isOn: keyGuardBinding)
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.small)
                }

                HStack(alignment: .center, spacing: 12) {
                    VStack(alignment: .leading, spacing: 1.5) {
                        Text(zh ? "切换应用时自动结束" : "End When Switching Apps")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(.primary)
                        settingsCaption(
                            zh
                                ? "当切换到其他窗口、锁屏或系统休眠时立即退出清洁遮罩"
                                : "Immediately closes the cleaning overlay when another app becomes active or macOS sleeps",
                            anchor: "settings.appSwitchCaption"
                        )
                    }
                    Spacer(minLength: 8)
                    Toggle("End When Switching Apps", isOn: switchExitBinding)
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.small)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(ScreenCareCardModifier(cornerRadius: 16))
            .layoutProbe("settings.behaviorCard")

            // Card 2: Language & Startup
            VStack(alignment: .leading, spacing: 10) {
                HStack(alignment: .center, spacing: 12) {
                    Text(zh ? "界面语言" : "Language")
                        .font(.system(size: 13, weight: .medium))
                        .foregroundStyle(.primary)
                    Spacer(minLength: 8)
                    HStack(spacing: 5) {
                        ForEach(AppLanguage.allCases) { lang in
                            let selected = controller.language == lang
                            Button {
                                controller.setLanguage(lang)
                            } label: {
                                ZStack {
                                    if lang == .system {
                                        Text("跟随系统").hidden().accessibilityHidden(true)
                                    }
                                    Text(languageTitle(lang))
                                        .foregroundStyle(selected ? Color.white : Color.primary)
                                }
                                    .font(.system(size: 11.5, weight: .medium, design: .rounded))
                                    .padding(.horizontal, 10)
                                    .frame(height: 24)
                                    .background(
                                        Capsule().fill(
                                            selected
                                                ? Color.accentColor
                                                : Color.primary.opacity(isDark ? 0.08 : 0.06)
                                        )
                                    )
                            }
                            .buttonStyle(.plain)
                            .layoutProbe("settings.language.\(lang.rawValue)", value: languageTitle(lang))
                        }
                    }
                }

                Divider()
                    .opacity(isDark ? 0.24 : 0.32)

                HStack(alignment: .center, spacing: 12) {
                    VStack(alignment: .leading, spacing: 2) {
                        Text(zh ? "登录时启动" : "Launch at Login")
                            .font(.system(size: 13, weight: .medium))
                            .foregroundStyle(.primary)
                        settingsCaption(
                            controller.loginFeedback
                                ?? (controller.needsLoginItemsApproval
                                    ? (zh ? "等待在“系统设置 › 登录项”中批准" : "Waiting for approval in System Settings › Login Items")
                                    : (zh ? "开机后在菜单栏随时可用" : "Keep Screen Care ready in the menu bar after sign-in")),
                            anchor: "settings.loginCaption",
                            warning: controller.loginFeedback != nil || controller.needsLoginItemsApproval
                        )
                    }
                    Spacer(minLength: 8)
                    Toggle("Launch at Login", isOn: loginBinding)
                        .labelsHidden()
                        .toggleStyle(.switch)
                        .controlSize(.small)
                }

                if controller.needsLoginItemsApproval {
                    ScreenCarePillButton(
                        title: zh ? "打开登录项设置" : "Open Login Items Settings",
                        prominent: false,
                        compact: true
                    ) {
                        controller.openLoginItemsSettings()
                    }
                    .layoutProbe("settings.loginLink")
                } else {
                    Color.clear.frame(width: 0, height: ScreenCarePillButton.compactHeight)
                        .allowsHitTesting(false)
                        .accessibilityHidden(true)
                }
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(ScreenCareCardModifier(cornerRadius: 16))
            .layoutProbe("settings.startupCard")

            // Card 3: Care Tip & Support / Privacy
            VStack(alignment: .leading, spacing: 8) {
                Text(zh ? "清洁贴士与隐私" : "Care Tip & Privacy")
                    .font(.system(size: 13.5, weight: .semibold, design: .rounded))
                    .foregroundStyle(.primary)

                Text(
                    zh
                        ? "请使用柔软无绒超细纤维布轻擦屏幕，避免直接喷洒液体。本应用完全离线运行，不收集任何个人数据。"
                        : "Wipe gently with a soft, lint-free microfiber cloth and never spray liquid directly onto the screen. Runs 100% offline with zero data collection."
                )
                .font(.system(size: 11.5, weight: .regular))
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
                .layoutProbe("settings.tipsText")

                HStack(spacing: 8) {
                    ScreenCarePillButton(
                        title: zh ? "帮助与支持" : "Support",
                        prominent: false,
                        compact: true
                    ) {
                        NSWorkspace.shared.open(Self.supportURL)
                    }
                    .layoutProbe("settings.support")
                    ScreenCarePillButton(
                        title: zh ? "隐私政策" : "Privacy Policy",
                        prominent: false,
                        compact: true
                    ) {
                        NSWorkspace.shared.open(Self.privacyURL)
                    }
                    .layoutProbe("settings.privacy")
                    Spacer(minLength: 0)
                }
                .layoutProbe("settings.links")
            }
            .padding(.horizontal, 16)
            .padding(.vertical, 13)
            .frame(maxWidth: .infinity, alignment: .leading)
            .modifier(ScreenCareCardModifier(cornerRadius: 16))
            .layoutProbe("settings.tipsCard")
        }
    }

    private func settingsCaption(_ text: String, anchor: String, warning: Bool = false) -> some View {
        Text(text)
            .font(.system(size: 11.5, weight: .regular))
            .foregroundStyle(warning ? Color.orange : Color.secondary)
            .lineLimit(2)
            .fixedSize(horizontal: false, vertical: true)
            .layoutProbe("\(anchor).text", value: text)
            .frame(height: Self.settingsCaptionHeight, alignment: .top)
            .frame(maxWidth: .infinity, alignment: .leading)
            .layoutProbe(anchor)
    }

    private func languageTitle(_ lang: AppLanguage) -> String {
        switch lang {
        case .system: return zh ? "跟随系统" : "Auto"
        case .english: return "English"
        case .simplifiedChinese: return "简体中文"
        }
    }
}

// MARK: - Full-Screen Inspection Surface & Floating Cleaning HUD

enum ScreenCareHUDCadence: Equatable, Sendable {
    case oneHertz
    case animated

    static func resolved(for session: ScreenCareSession, reduceMotion: Bool) -> Self {
        session.deadline == nil || reduceMotion ? .oneHertz : .animated
    }
}

struct ScreenCareOverlayView: View {
    @ObservedObject var controller: ScreenCareController
    let showsHUD: Bool

    private static let hudBottomInset: CGFloat = 42
    private static let hudHorizontalInset: CGFloat = 16
    private static let hudTimerTextWidth: CGFloat = 120
    private static let hudSubtitleHeight: CGFloat = 14

    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    private var zh: Bool { controller.isChinese }

    var body: some View {
        let session = controller.activeSession
        let surface = session?.surface ?? controller.selectedSurface

        ZStack {
            InspectionSurfaceCanvas(surface: surface)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture {
                    if session?.controlsVisible == false {
                        controller.setControlsVisible(true)
                    }
                }

            if showsHUD, let session {
                if session.controlsVisible {
                    VStack {
                        Spacer()
                        floatingHUD(session: session)
                            .padding(.bottom, Self.hudBottomInset)
                    }
                    .transition(.identity)
                } else {
                    VStack {
                        Spacer()
                        Text(
                            zh
                                ? "点击屏幕任意处显示控制栏 · 按 Esc 退出"
                                : "Click anywhere to show controls · Press Esc to exit"
                        )
                        .font(.system(size: 12, weight: .medium, design: .rounded))
                        .foregroundStyle(surface.usesLightForeground ? Color.white.opacity(0.32) : Color.black.opacity(0.34))
                        .layoutProbe("hud.showHint")
                        .padding(.bottom, 26)
                    }
                }
            }
        }
    }

    @ViewBuilder
    private func floatingHUD(session: ScreenCareSession) -> some View {
        switch ScreenCareHUDCadence.resolved(for: session, reduceMotion: reduceMotion) {
        case .oneHertz:
            TimelineView(.periodic(from: .now, by: 1.0)) { _ in
                floatingHUDContent(session: session)
            }
        case .animated:
            TimelineView(.animation) { _ in
                floatingHUDContent(session: session)
            }
        }
    }

    private func floatingHUDContent(session: ScreenCareSession) -> some View {
        let darkHUD = session.surface.usesLightForeground

        return ViewThatFits(in: .horizontal) {
            HStack(spacing: 14) {
                hudTimer(session: session)
                Divider().frame(height: 28)
                hudSwatches(session: session)
                Divider().frame(height: 28)
                hudActions(spacing: 14)
            }
            .modifier(ScreenCareHUDChrome(dark: darkHUD, compact: false))
            .layoutProbe("hud.panel", value: "wide")
            .fixedSize(horizontal: true, vertical: false)

            VStack(spacing: 8) {
                hudSwatches(session: session)
                HStack(spacing: 12) {
                    hudTimer(session: session)
                    hudActions(spacing: 12)
                }
            }
            .modifier(ScreenCareHUDChrome(dark: darkHUD, compact: true))
            .layoutProbe("hud.panel", value: "compact")
            .fixedSize(horizontal: true, vertical: false)
        }
        .padding(.horizontal, Self.hudHorizontalInset)
        .environment(\.colorScheme, darkHUD ? .dark : .light)
    }

    private func hudTimer(session: ScreenCareSession) -> some View {
        let now = controller.sessionTime
        let seconds = session.remainingSeconds(at: now) ?? session.elapsedSeconds(at: now)
        let clock = ScreenCareSession.formatClock(seconds: seconds)
        let subtitle = hudSubtitle(session: session)

        return HStack(spacing: 10) {
            ZStack {
                Circle()
                    .stroke(Color.primary.opacity(0.14), lineWidth: 3)
                if let fraction = session.remainingFraction(at: now) {
                    Circle()
                        .trim(from: 0, to: fraction)
                        .stroke(
                            LinearGradient(
                                colors: [Color.cyan, Color.blue],
                                startPoint: .topLeading,
                                endPoint: .bottomTrailing
                            ),
                            style: StrokeStyle(lineWidth: 3, lineCap: .round)
                        )
                        .rotationEffect(.degrees(-90))
                } else {
                    Image(systemName: "sparkles")
                        .font(.system(size: 11, weight: .semibold))
                        .foregroundStyle(Color.accentColor)
                }
            }
            .frame(width: 28, height: 28)
            .accessibilityHidden(true)

            VStack(alignment: .leading, spacing: 1) {
                Text(clock)
                    .font(.system(size: 18, weight: .medium, design: .rounded).monospacedDigit())
                    .foregroundStyle(.primary)
                    .lineLimit(1)
                    .contentTransition(.numericText(countsDown: session.deadline != nil))
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .accessibilityLabel(clock)
                    .layoutProbe("hud.clock", value: clock)

                Text(subtitle)
                    .font(.system(size: 10.5, weight: .medium))
                    .foregroundStyle(.secondary)
                    .lineLimit(1)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .frame(height: Self.hudSubtitleHeight)
                    .accessibilityLabel(subtitle)
                    .layoutProbe("hud.subtitle", value: subtitle)
            }
            .frame(width: Self.hudTimerTextWidth)
        }
    }

    private func hudSwatches(session: ScreenCareSession) -> some View {
        HStack(spacing: 7) {
            ForEach(InspectionSurface.allCases) { surface in
                let title = surface.title(isChinese: zh)
                let selected = session.surface == surface
                Button {
                    controller.selectSurface(surface)
                } label: {
                    SurfaceDotSwatch(surface: surface, selected: selected)
                }
                .buttonStyle(.plain)
                .help(title)
                .accessibilityLabel(title)
                .accessibilityAddTraits(selected ? .isSelected : [])
                .layoutProbe("hud.swatch.\(surface.rawValue)", value: selected ? "selected" : nil)
            }
        }
    }

    private func hudActions(spacing: CGFloat) -> some View {
        HStack(spacing: spacing) {
            ScreenCareCircleButton(
                systemName: "eye.slash",
                accessibilityLabel: zh ? "隐藏控制栏" : "Hide Controls"
            ) {
                controller.setControlsVisible(false)
            }
            .help(zh ? "隐藏控制栏以便整屏擦拭" : "Hide controls while wiping")
            .layoutProbe("hud.hide")

            ScreenCarePillButton(
                title: zh ? "结束清洁 (Esc)" : "End Cleaning (Esc)",
                prominent: true,
                compact: true,
                sizingTitle: "End Cleaning (Esc)"
            ) {
                controller.endCleaning(completed: false)
            }
            .layoutProbe("hud.exit")
        }
    }

    private func hudSubtitle(session: ScreenCareSession) -> String {
        if controller.foregroundKeyGuardEnabled && session.absorbedKeyCount > 0 {
            return zh
                ? "已忽略 \(session.absorbedKeyCount) 次前台按键"
                : "\(session.absorbedKeyCount) \(session.absorbedKeyCount == 1 ? "key" : "keys") ignored"
        }
        return session.surface.title(isChinese: zh)
    }
}

private struct ScreenCareHUDChrome: ViewModifier {
    let dark: Bool
    let compact: Bool

    func body(content: Content) -> some View {
        content.padding(.horizontal, 16)
            .padding(.vertical, 11)
            .background { chrome }
            .shadow(color: Color.black.opacity(dark ? 0.45 : 0.18), radius: 22, y: 10)
    }

    @ViewBuilder
    private var chrome: some View {
        if compact {
            chrome(in: RoundedRectangle(cornerRadius: 24, style: .continuous))
        } else {
            chrome(in: Capsule(style: .circular))
        }
    }

    private func chrome(in shape: some InsettableShape) -> some View {
        shape.fill(dark ? AnyShapeStyle(.ultraThinMaterial) : AnyShapeStyle(.regularMaterial))
            .overlay(shape.strokeBorder(Color.white.opacity(dark ? 0.24 : 0.45), lineWidth: 0.9))
    }
}

// MARK: - Surface Renderers

private struct InspectionSurfaceCanvas: View {
    let surface: InspectionSurface

    var body: some View {
        switch surface {
        case .pureBlack:
            Color.black
        case .pureWhite:
            Color.white
        case .neutralGray:
            Color(red: 0.50, green: 0.50, blue: 0.50)
        case .pixelRed:
            Color(red: 1.0, green: 0.0, blue: 0.0)
        case .pixelGreen:
            Color(red: 0.0, green: 1.0, blue: 0.0)
        case .pixelBlue:
            Color(red: 0.0, green: 0.0, blue: 1.0)
        case .alignmentGrid:
            ZStack {
                Color(red: 0.07, green: 0.08, blue: 0.10)
                Canvas { context, size in
                    let step: CGFloat = 64
                    var gridPath = Path()
                    var x: CGFloat = step
                    while x < size.width {
                        gridPath.move(to: CGPoint(x: x, y: 0))
                        gridPath.addLine(to: CGPoint(x: x, y: size.height))
                        x += step
                    }
                    var y: CGFloat = step
                    while y < size.height {
                        gridPath.move(to: CGPoint(x: 0, y: y))
                        gridPath.addLine(to: CGPoint(x: size.width, y: y))
                        y += step
                    }
                    context.stroke(gridPath, with: .color(.white.opacity(0.09)), lineWidth: 1)

                    // Subtle center quadrants for systematic wiping
                    var centerPath = Path()
                    centerPath.move(to: CGPoint(x: size.width * 0.5, y: 0))
                    centerPath.addLine(to: CGPoint(x: size.width * 0.5, y: size.height))
                    centerPath.move(to: CGPoint(x: 0, y: size.height * 0.5))
                    centerPath.addLine(to: CGPoint(x: size.width, y: size.height * 0.5))
                    context.stroke(centerPath, with: .color(.cyan.opacity(0.24)), lineWidth: 1)
                }
            }
        }
    }
}

private struct SurfaceSwatchView: View {
    let surface: InspectionSurface

    var body: some View {
        switch surface {
        case .pureBlack:
            Color(red: 0.06, green: 0.06, blue: 0.08)
        case .pureWhite:
            Color(red: 0.96, green: 0.97, blue: 0.99)
        case .neutralGray:
            Color(red: 0.52, green: 0.53, blue: 0.55)
        case .alignmentGrid:
            ZStack {
                Color(red: 0.09, green: 0.11, blue: 0.15)
                Canvas { context, size in
                    var path = Path()
                    for frac in [0.25, 0.5, 0.75] {
                        path.move(to: CGPoint(x: size.width * frac, y: 0))
                        path.addLine(to: CGPoint(x: size.width * frac, y: size.height))
                        path.move(to: CGPoint(x: 0, y: size.height * frac))
                        path.addLine(to: CGPoint(x: size.width, y: size.height * frac))
                    }
                    context.stroke(path, with: .color(.cyan.opacity(0.38)), lineWidth: 0.8)
                }
            }
        case .pixelRed:
            Color.red
        case .pixelGreen:
            Color.green
        case .pixelBlue:
            Color.blue
        }
    }
}

private struct SurfaceDotSwatch: View {
    let surface: InspectionSurface
    let selected: Bool

    var body: some View {
        ZStack {
            Circle()
                .fill(dotColor)
                .frame(width: 20, height: 20)
                .overlay {
                    if surface == .alignmentGrid {
                        Image(systemName: "grid")
                            .font(.system(size: 9.5, weight: .semibold))
                            .foregroundStyle(Color.cyan.opacity(0.9))
                    }
                }
                .overlay(
                    Circle()
                        .strokeBorder(
                            selected ? Color.accentColor : Color.primary.opacity(0.32),
                            lineWidth: selected ? 2.2 : 0.8
                        )
                )
        }
        .frame(width: 24, height: 24)
    }

    private var dotColor: Color {
        switch surface {
        case .pureBlack: return Color.black
        case .pureWhite: return Color.white
        case .neutralGray: return Color(red: 0.52, green: 0.52, blue: 0.52)
        case .alignmentGrid: return Color(red: 0.10, green: 0.13, blue: 0.18)
        case .pixelRed: return Color(red: 0.95, green: 0.22, blue: 0.22)
        case .pixelGreen: return Color(red: 0.18, green: 0.82, blue: 0.34)
        case .pixelBlue: return Color(red: 0.14, green: 0.46, blue: 0.98)
        }
    }
}

// MARK: - Native Liquid Glass Shared Controls

private struct ScreenCareCardModifier: ViewModifier {
    let cornerRadius: CGFloat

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
            content
                .background(shape.fill(Color.white.opacity(isDark ? 0.065 : 0.26)))
                .overlay(
                    shape.strokeBorder(
                        LinearGradient(
                            colors: [
                                Color.white.opacity(isDark ? 0.20 : 0.65),
                                Color.white.opacity(isDark ? 0.05 : 0.20)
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

private struct ScreenCareCircleButton: View {
    let systemName: String
    let accessibilityLabel: String
    let action: () -> Void

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency
    @State private var hovered = false

    var body: some View {
        Button(action: action) {
            Image(systemName: systemName)
                .font(.system(size: 13, weight: .semibold))
                .foregroundStyle(.primary)
                .frame(width: 30, height: 30)
                .contentShape(Circle())
                .modifier(ScreenCareGlassCircleModifier(hovered: hovered))
        }
        .buttonStyle(.plain)
        .onHover { hovered = $0 }
        .accessibilityLabel(accessibilityLabel)
    }
}

private struct ScreenCareGlassCircleModifier: ViewModifier {
    let hovered: Bool
    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    func body(content: Content) -> some View {
#if compiler(>=6.2)
        if #available(macOS 26.0, *), !reduceTransparency {
            content.glassEffect(.regular.interactive(), in: .circle)
        } else {
            fallback(content)
        }
#else
        fallback(content)
#endif
    }

    private func fallback(_ content: Content) -> some View {
        let isDark = colorScheme == .dark
        return content
            .background(
                Circle().fill(
                    reduceTransparency
                        ? Color(nsColor: .controlBackgroundColor)
                        : Color.primary.opacity(hovered ? (isDark ? 0.16 : 0.12) : (isDark ? 0.08 : 0.06))
                )
            )
            .overlay(
                Circle().strokeBorder(Color.primary.opacity(isDark ? 0.16 : 0.12), lineWidth: 0.75)
            )
    }
}

private struct ScreenCarePillButton: View {
    static let compactHeight: CGFloat = 32

    let title: String
    let prominent: Bool
    var compact: Bool = false
    var sizingTitle: String? = nil
    let action: () -> Void

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency
    @State private var hovered = false

    var body: some View {
        Button(action: action) {
            ZStack {
                if let sizingTitle {
                    pillText(sizingTitle).hidden().accessibilityHidden(true)
                }
                pillText(title)
            }
                .foregroundStyle(prominent ? AnyShapeStyle(Color.white) : AnyShapeStyle(.primary))
                .padding(.horizontal, compact ? 14 : 20)
                .frame(height: compact ? Self.compactHeight : 42)
                .contentShape(Capsule())
                .modifier(ScreenCareGlassPillModifier(prominent: prominent, hovered: hovered))
        }
        .buttonStyle(.plain)
        .onHover { hovered = $0 }
    }

    private func pillText(_ title: String) -> some View {
        Text(title)
            .font(.system(size: compact ? 12.5 : 14, weight: .semibold, design: .rounded))
            .lineLimit(1)
            .fixedSize(horizontal: true, vertical: false)
    }
}

private struct ScreenCareGlassPillModifier: ViewModifier {
    let prominent: Bool
    let hovered: Bool

    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.accessibilityReduceTransparency) private var reduceTransparency

    func body(content: Content) -> some View {
#if compiler(>=6.2)
        if #available(macOS 26.0, *), !reduceTransparency {
            if prominent {
                content.glassEffect(.regular.tint(Color.accentColor).interactive(), in: .capsule)
            } else {
                content.glassEffect(.regular.interactive(), in: .capsule)
            }
        } else {
            fallback(content)
        }
#else
        fallback(content)
#endif
    }

    private func fallback(_ content: Content) -> some View {
        let isDark = colorScheme == .dark
        let fill: Color = prominent
            ? (hovered ? Color.accentColor.opacity(0.92) : Color.accentColor)
            : (reduceTransparency
               ? Color(nsColor: .controlBackgroundColor)
               : Color.primary.opacity(hovered ? (isDark ? 0.16 : 0.12) : (isDark ? 0.09 : 0.06)))
        return content
            .background(Capsule(style: .circular).fill(fill))
            .overlay(
                Capsule(style: .circular).strokeBorder(
                    prominent ? Color.white.opacity(0.28) : Color.primary.opacity(isDark ? 0.16 : 0.12),
                    lineWidth: 0.75
                )
            )
    }
}
