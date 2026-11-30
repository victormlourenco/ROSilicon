import Foundation

/// Anti-aliasing in ROMetal, chosen behind ⌥ once ROMetal is the backend.
///
/// FXAA smooths the jagged edges of the 3D world — ground, buildings,
/// models, characters — and nothing else: ROMetal runs it once the game has
/// drawn its world and before it draws the interface, so text and windows
/// stay sharp. For more, render scale at 3× or 4× is supersampling.
enum ROMetalAntiAliasing: String, CaseIterable, Identifiable, Sendable {
    // The raw values are what ROMETAL_AA takes.
    case off
    case fxaa

    static let `default` = ROMetalAntiAliasing.off

    var id: String { rawValue }

    var menuLabel: String {
        switch self {
        case .off: Strings.menuAAOff
        case .fxaa: Strings.menuAAFXAA
        }
    }

    /// Sets `ROMETAL_AA`, which `rometal.so` reads. Set ahead of the menu's
    /// extra variables, so one written there still wins.
    func apply(to environment: inout [String: String]) {
        guard self != .off else { return }
        environment["ROMETAL_AA"] = rawValue
    }
}
