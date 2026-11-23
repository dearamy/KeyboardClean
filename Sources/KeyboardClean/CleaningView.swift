import SwiftUI

struct CleaningView: View {
    static let size = CGSize(width: 420, height: 370)
    @ObservedObject var controller: SessionController

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            header
            switch controller.display {
            case .ready:
                readyContent
            case .preparing:
                Text("Release the shortcut and pointer buttons to start cleaning.")
                    .foregroundStyle(.secondary)
                Spacer(minLength: 0)
                primaryButton("Cancel", action: controller.endFromWindow)
            case let .locked(mode, seconds, holdProgress):
                lockedContent(mode: mode, seconds: seconds, holdProgress: holdProgress)
            }
        }
        .padding(.horizontal, 24)
        .padding(.top, 32)
        .padding(.bottom, 20)
        .frame(width: Self.size.width, height: Self.size.height, alignment: .topLeading)
    }

    private var header: some View {
        let title: String
        let icon: String
        switch controller.display {
        case .ready: (title, icon) = ("KeyboardClean", "keyboard")
        case .preparing: (title, icon) = ("Starting Cleaning Mode", "keyboard")
        case .locked: (title, icon) = ("Cleaning in Progress", "lock.fill")
        }

        return HStack(spacing: 12) {
            Image(systemName: icon)
                .font(.system(size: 21, weight: .medium))
                .foregroundStyle(Color.accentColor)
                .frame(width: 42, height: 42)
                .background(Color.accentColor.opacity(0.12), in: RoundedRectangle(cornerRadius: 10))
                .accessibilityHidden(true)
            Text(title)
                .font(.title2.bold())
                .accessibilityAddTraits(.isHeader)
        }
    }

    @ViewBuilder
    private var readyContent: some View {
        if let notice = controller.notice {
            Text(notice.message)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }

        if let check = controller.permissionCheck {
            VStack(alignment: .leading, spacing: 3) {
                Text(check.summary).fontWeight(.medium)
                Text("Checked at \(check.checkedAt.formatted(.dateTime.hour().minute().second()))")
                    .foregroundStyle(.secondary)
            }
            .font(.callout)
        }

        if controller.notice?.showsPermissionControls != true {
            modePicker
            shortcutStatus
            if controller.notice == nil && controller.permissionCheck == nil {
                touchIDNote
            }
        }

        Spacer(minLength: 0)

        switch controller.notice {
        case .accessRequired:
            primaryButton("Open Privacy & Security", action: InputAccess.openAccessibilitySettings)
            permissionActions
        case .tapUnavailable:
            primaryButton("Open Input Monitoring", action: InputAccess.openInputMonitoringSettings)
            permissionActions
        default:
            primaryButton("Start Cleaning", action: controller.startCleaning)
        }
    }

    private var modePicker: some View {
        VStack(alignment: .leading, spacing: 7) {
            Text("Cleaning Mode").font(.headline)
            Picker("Cleaning Mode", selection: Binding(get: { controller.mode }, set: controller.selectMode)) {
                ForEach(CleaningMode.allCases, id: \.self) { mode in
                    Text(mode.title).tag(mode)
                }
            }
            .pickerStyle(.radioGroup)
            .labelsHidden()
            Text(controller.mode.help)
                .font(.callout)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    @ViewBuilder
    private var shortcutStatus: some View {
        if controller.shortcutAvailable {
            HStack {
                Text("Start selected mode")
                    .foregroundStyle(.secondary)
                Spacer()
                shortcut
            }
            .font(.callout)
        } else {
            Text("The shortcut is unavailable. Another app may be using it.")
                .font(.callout)
                .foregroundStyle(.secondary)
        }

    }

    private var permissionActions: some View {
        HStack {
            Button("Show App in Finder", action: InputAccess.revealApp)
            Spacer()
            Button("Check Again", action: controller.checkPermissionAgain)
        }
    }

    private func lockedContent(mode: CleaningMode, seconds: Int, holdProgress: Double) -> some View {
        Group {
            Text("Locked: \(mode.title)")
                .font(.headline)

            HStack(alignment: .firstTextBaseline) {
                Text("Auto-unlock in")
                    .foregroundStyle(.secondary)
                Spacer()
                Text(String(format: "%d:%02d", seconds / 60, seconds % 60))
                    .font(.title.monospacedDigit())
                    .accessibilityLabel("\(seconds) seconds remaining")
            }

            VStack(alignment: .leading, spacing: 7) {
                HStack {
                    Text("Hold for 2 seconds to unlock")
                        .foregroundStyle(.secondary)
                    Spacer()
                    shortcut
                }
                .font(.callout)
                ProgressView(value: holdProgress)
                    .accessibilityLabel("Shortcut hold progress")
            }

            touchIDNote
            Spacer(minLength: 0)
            if !mode.includesPointer {
                primaryButton("Unlock Keyboard", action: controller.endFromWindow)
            }
        }
    }

    private var touchIDNote: some View {
        Label("Pressing Touch ID can still lock your Mac.", systemImage: "touchid")
            .font(.callout)
            .foregroundStyle(.secondary)
    }

    private var shortcut: some View {
        Text(CleaningShortcut.label)
            .font(.system(.callout, design: .monospaced).weight(.medium))
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .background(.quaternary, in: RoundedRectangle(cornerRadius: 5))
            .accessibilityLabel(CleaningShortcut.spokenLabel)
    }

    private func primaryButton(_ title: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            Text(title).frame(maxWidth: .infinity)
        }
        .buttonStyle(.borderedProminent)
        .controlSize(.large)
    }
}
