import SwiftUI

/// Liquid Glass, and somewhere for it to sit.

// MARK: - Backdrop

/// Glass refracts whatever is behind it, so a flat window background renders it
/// all but invisible. This is that something: the window's own colour, washed
/// with two soft blooms the cards above then pick up and bend.
///
/// Both blooms are kept faint. They have to read through `.background` in light
/// mode without turning the window into a poster, and the glass amplifies them
/// where the cards overlap.
struct GlassBackdrop: View {
    var body: some View {
        Rectangle()
            .fill(.background)
            .overlay(alignment: .topLeading) {
                bloom(.accentColor, opacity: 0.30, offset: -170)
            }
            .overlay(alignment: .bottomTrailing) {
                bloom(.indigo, opacity: 0.24, offset: 170)
            }
            .ignoresSafeArea()
    }

    /// A circle of colour fading to nothing, pulled out past the corner it is
    /// aligned to so that only its falloff lands in the window and no seam shows
    /// where it ends.
    private func bloom(_ colour: Color, opacity: Double, offset: CGFloat) -> some View {
        Circle()
            .fill(
                RadialGradient(
                    colors: [colour.opacity(opacity), colour.opacity(0)],
                    center: .center, startRadius: 0, endRadius: 320)
            )
            .frame(width: 640, height: 640)
            .offset(x: offset, y: offset)
            .blur(radius: 40)
            .allowsHitTesting(false)
    }
}

// MARK: - Cards

extension View {
    /// The pane shape the window is built from: content lifted off the backdrop
    /// on a sheet of glass.
    func glassCard(cornerRadius: CGFloat = 16) -> some View {
        glassEffect(
            .regular, in: RoundedRectangle(cornerRadius: cornerRadius, style: .continuous))
    }

    func glassButton() -> some View {
        buttonStyle(.glass)
    }

    /// The one call to action in the window: Play.
    ///
    /// Not `.glassProminent`, which fills the capsule with the accent colour
    /// until nothing shows through — beside the glass around it, it reads as a
    /// painted button rather than a lit one. Tinting regular glass keeps the
    /// backdrop visible through it and still leaves no doubt which button is
    /// the one to press.
    func glassActionButton() -> some View {
        buttonStyle(TintedGlassButtonStyle())
    }

    /// A menu as a button rather than as a bare label. The label form has no
    /// button behind it, so nothing answers the pointer: no hover, no press.
    /// This gives the menus the same glass — and the same reactions — as the
    /// buttons below them.
    func glassMenuButton() -> some View {
        menuStyle(.button).buttonStyle(.glass)
    }
}

/// Regular glass under the accent colour, mixed thinly enough to stay glass.
///
/// A style rather than a `glassEffect` at the call site because the button
/// spends most of its life disabled — there is nothing to play until the game
/// is installed — and only a view can read `isEnabled`.
private struct TintedGlassButtonStyle: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        Surface(configuration: configuration)
    }

    /// Glass has an `interactive()` mode that lights and springs under a
    /// press, and it is no use here: it answers presses that land on the glass
    /// itself, and inside a button style the button has already taken them. So
    /// the motion is driven from the state the style is given instead — the
    /// press from the configuration, the pointer from `onHover`, since a style
    /// is told about one and not the other.
    private struct Surface: View {
        let configuration: Configuration
        @Environment(\.isEnabled) private var isEnabled
        @State private var hovering = false

        var body: some View {
            configuration.label
                .font(.body.weight(.medium))
                // Tuned to stand the same height as a large `.glass` button,
                // which is what Install and Cancel beside it are.
                .padding(.horizontal, 18)
                .padding(.vertical, 6)
                .glassEffect(.regular.tint(tint), in: Capsule(style: .continuous))
                .scaleEffect(configuration.isPressed ? 0.96 : 1)
                .opacity(isEnabled ? 1 : 0.5)
                .onHover { hovering = $0 }
                .animation(.easeOut(duration: 0.12), value: hovering)
                .animation(.spring(response: 0.22, dampingFraction: 0.6),
                           value: configuration.isPressed)
        }

        /// Deeper under the pointer, deeper again under a press, and gone when
        /// there is nothing to play.
        private var tint: Color {
            guard isEnabled else { return .accentColor.opacity(0) }
            if configuration.isPressed { return .accentColor.opacity(0.70) }
            return .accentColor.opacity(hovering ? 0.58 : 0.45)
        }
    }
}
