import SwiftUI

struct CleaningView: View {
    static let size = CGSize(width: 390, height: 300)
    @ObservedObject var controller: SessionController

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            header
            switch controller.display {
            case .ready:
                readyContent
            case .preparing:
                Text("Release the shortcut to start cleaning.")
                    .foregroundStyle(.secondary)
                Spacer(minLength: 0)
                primaryButton("Cancel", action: controller.endFromWindow)
            case let .locked(seconds, holdProgress):
                lockedContent(seconds: seconds, holdProgress: holdProgress)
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
        case .locked: (title, icon) = ("Keyboard Locked", "lock.fill")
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
        } else {
            Text("Pause keyboard input while you wipe the keys. Your mouse and trackpad stay active.")
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }

        if controller.shortcutAvailable {
            HStack {
                Text("Start from any app")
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

        Spacer(minLength: 0)

        switch controller.notice {
        case .accessRequired:
            primaryButton("Open Accessibility Settings", action: InputAccess.openAccessibilitySettings)
            Button("Check Again", action: controller.checkPermissionAgain)
                .frame(maxWidth: .infinity)
        case .tapUnavailable:
            primaryButton("Open Input Monitoring", action: InputAccess.openInputMonitoringSettings)
            Button("Check Again", action: controller.checkPermissionAgain)
                .frame(maxWidth: .infinity)
        default:
            primaryButton("Lock Keyboard", action: controller.startCleaning)
        }
    }

    private func lockedContent(seconds: Int, holdProgress: Double) -> some View {
        Group {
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

            Spacer(minLength: 0)
            primaryButton("Unlock Keyboard", action: controller.endFromWindow)
        }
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
