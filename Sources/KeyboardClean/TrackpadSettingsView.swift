import SwiftUI

struct TrackpadSettingsView: View {
    @ObservedObject var controller: SessionController
    @State private var editingWindow: Double?

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            VStack(alignment: .leading, spacing: 9) {
                VStack(alignment: .leading, spacing: 4) {
                    Toggle("Three-Finger Middle Click", isOn: Binding(
                        get: { controller.threeFingerMiddleClick }, set: controller.setMiddleClick
                    ))
                    diagnosticSlot {
                        if controller.middleClickUnavailable { permissionLink }
                    }
                }
                Divider()
                VStack(alignment: .leading, spacing: 4) {
                    Toggle("Double-Tap Drag", isOn: Binding(
                        get: { controller.tapDragEnabled }, set: controller.setTapDrag
                    ))
                    Text("Tap once, then touch again and slide with one finger. Lift to drop immediately.")
                        .font(.system(size: 12))
                        .foregroundStyle(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                    diagnosticSlot {
                        if let issue = controller.tapDragIssue {
                            switch issue {
                            case .systemDragging:
                                Button("Paused. Turn off “Use trackpad for dragging” in Trackpad Options.") {
                                    InputAccess.openTrackpadSettings(dragging: true)
                                }
                                .layoutProbe("trackpad.draggingLink")
                            case .tapToClickOff:
                                Button("Paused. Turn on “Tap to click” in Trackpad settings.") {
                                    InputAccess.openTrackpadSettings(dragging: false)
                                }
                                .layoutProbe("trackpad.tapToClickLink")
                            case .access:
                                if !controller.middleClickUnavailable { permissionLink }
                            }
                        }
                    }
                }
                tapWindowControl
                    .layoutProbe("trackpad.tapWindow")
                    .disabled(!controller.tapDragEnabled)
            }
            .buttonStyle(.link)
            .toggleStyle(.switch)
            .controlSize(.small)
            .font(.system(size: 13.5, weight: .semibold, design: .rounded))
            .padding(16)
            .modifier(TranslucentCardModifier(cornerRadius: 16, hovered: false))
            DragTestView().layoutProbe("trackpad.dragTest")
            Text("Both gestures pause during cleaning and shortcut recording.")
                .font(.system(size: 11.5))
                .foregroundStyle(.secondary)
                .padding(.horizontal, 6)
                .layoutProbe("trackpad.footer")
        }
        .layoutProbe("trackpad.content")
    }

    private func diagnosticSlot<Content: View>(@ViewBuilder content: () -> Content) -> some View {
        ZStack(alignment: .leading, content: content)
            .font(.system(size: 11.5, weight: .medium))
            .frame(height: 18)
            .frame(maxWidth: .infinity, alignment: .leading)
    }

    private var tapWindowControl: some View {
        let range = TapDragWindow.range
        let value = Binding<Double>(
            get: { editingWindow ?? Double(controller.tapDragWindow.milliseconds) },
            set: { milliseconds in
                // A keyboard or accessibility adjustment can be a single write
                // with no accompanying pointer editing session.
                if editingWindow == nil {
                    controller.setTapDragWindow(Int(milliseconds.rounded()))
                } else {
                    editingWindow = milliseconds
                }
            }
        )
        return VStack(alignment: .leading, spacing: 7) {
            HStack(spacing: 12) {
                Text("Second tap window")
                Slider(value: value, in: Double(range.lowerBound)...Double(range.upperBound),
                       step: 10, onEditingChanged: editWindow)
                    .accessibilityLabel("Second tap window in milliseconds")
                Text("\(Int(value.wrappedValue.rounded())) ms")
                    .monospacedDigit()
                    .frame(width: 54, alignment: .trailing)
            }
            .font(.system(size: 12))
            Text("Shorter intervals make single taps feel faster. Default is \(TapDragWindow.standard.milliseconds) ms.")
                .font(.system(size: 11.5))
                .foregroundStyle(.secondary)
        }
    }

    private func editWindow(_ editing: Bool) {
        // Don't recreate the event tap while it's driving the slider itself.
        if editing {
            editingWindow = Double(controller.tapDragWindow.milliseconds)
        } else if let editingWindow {
            controller.setTapDragWindow(Int(editingWindow.rounded()))
            self.editingWindow = nil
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
        .layoutProbe("trackpad.permissionLink")
    }
}

private struct DragTestView: View {
    @State private var progress = 0.0
    @GestureState private var dragging = false
    @State private var didDrop = false

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            HStack {
                Text("Try dragging here")
                Spacer()
                ZStack(alignment: .trailing) {
                    Text("Slide the handle").hidden().accessibilityHidden(true)
                    Text(dragging ? "Dragging…" : didDrop ? "Released" : "Slide the handle")
                        .foregroundStyle(dragging || didDrop ? Color.accentColor : Color.secondary)
                }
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
    }
}
