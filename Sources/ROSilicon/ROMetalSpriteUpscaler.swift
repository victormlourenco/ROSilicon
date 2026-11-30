import Foundation

/// Sprite upscaling in ROMetal, chosen behind ⌥ once ROMetal is the backend.
///
/// The game draws each character's sprites into a render target of its own,
/// and that onto the picture, scaled with the camera's zoom and smoothed — so
/// by the time there is a picture, a filter on the whole of it finds no
/// sprite edges, only the interface's. This works on the sprites instead:
/// every texture drawn into such a target is drawn from a copy upscaled 2×
/// with MMPX or xBR, and those targets are drawn at the render scale like the
/// picture, so the detail reaches the screen. It needs a render scale of 2× or
/// more: the menu greys it out at 1×, and the launcher does not apply it. Text and the
/// interface are left exactly as they are.
enum ROMetalSpriteUpscaler: String, CaseIterable, Identifiable, Sendable {
    // The raw values are what ROMETAL_SPRITES takes.
    case off
    case mmpx
    case xbr

    static let `default` = ROMetalSpriteUpscaler.off

    var id: String { rawValue }

    var menuLabel: String {
        switch self {
        case .off: Strings.menuSpritesOff
        case .mmpx: Strings.menuSpritesMMPX
        case .xbr: Strings.menuSpritesXBR
        }
    }

    /// How the log names it.
    var label: String {
        switch self {
        case .off: "off"
        case .mmpx: "MMPX"
        case .xbr: "xBR"
        }
    }

    /// Sets `ROMETAL_SPRITES`, which `rometal.so` reads. Set ahead of the
    /// menu's extra variables, so one written there still wins.
    func apply(to environment: inout [String: String]) {
        guard self != .off else { return }
        environment["ROMETAL_SPRITES"] = rawValue
    }
}
