import SwiftUI

// The normal view hierarchy does not install any geometry readers for these anchors.
struct LayoutProbe: PreferenceKey {
    struct Sample: Equatable {
        let frame: CGRect
        let isEnabled: Bool
        let value: String?
    }

    static let coordinateSpace = "KeyboardClean.LayoutProbe"
    static let defaultValue: [String: [Sample]] = [:]

    static func reduce(value: inout [String: [Sample]], nextValue: () -> [String: [Sample]]) {
        value.merge(nextValue(), uniquingKeysWith: +)
    }
}

private struct LayoutProbeEnabled: EnvironmentKey {
    static let defaultValue = false
}

extension EnvironmentValues {
    var reportsLayout: Bool {
        get { self[LayoutProbeEnabled.self] }
        set { self[LayoutProbeEnabled.self] = newValue }
    }
}

extension View {
    func layoutProbe(_ name: String?, value: String? = nil) -> some View {
        modifier(LayoutProbeModifier(name: name, value: value))
    }
}

private struct LayoutProbeModifier: ViewModifier {
    let name: String?
    let value: String?
    @Environment(\.reportsLayout) private var reportsLayout
    @Environment(\.isEnabled) private var isEnabled

    func body(content: Content) -> some View {
        content.background {
            if reportsLayout, let name {
                GeometryReader { geometry in
                    Color.clear.preference(key: LayoutProbe.self, value: [
                        name: [LayoutProbe.Sample(
                            frame: geometry.frame(in: .named(LayoutProbe.coordinateSpace)),
                            isEnabled: isEnabled,
                            value: value
                        )]
                    ])
                }
                .allowsHitTesting(false)
                .accessibilityHidden(true)
            }
        }
    }
}
