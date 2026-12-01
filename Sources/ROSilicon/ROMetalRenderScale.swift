import Foundation

/// How many times the client's resolution ROMetal draws at, chosen behind ⌥
/// once ROMetal is the backend.
///
/// The client still runs at its own resolution and never sees the
/// difference: ROMetal draws the backbuffer, and the targets its size, at this
/// many times that, and the screen gets the result. On a Retina screen 2× is
/// one drawn pixel per screen pixel; 3× and 4× draw more than the screen
/// shows and average it down, which smooths edges further at several times
/// the GPU work (see Renderer/docs/settings.md, Render scale). Sprite upscaling needs at
/// least 2×, and is unavailable at 1×.
enum ROMetalRenderScale: Int, CaseIterable, Identifiable, Sendable {
    case x1 = 1, x2, x3, x4

    /// The client's own resolution, as ROMetal has always drawn it.
    static let `default` = ROMetalRenderScale.x1

    var id: Int { rawValue }

    var menuLabel: String {
        switch self {
        case .x1: Strings.menuRenderScaleNative
        case .x2: Strings.menuRenderScale2x
        case .x3: Strings.menuRenderScale3x
        case .x4: Strings.menuRenderScale4x
        }
    }

    /// Sets `ROMETAL_RENDER_SCALE`, which `rometal.so` reads, for anything but
    /// 1×. Set ahead of the menu's extra variables, so one written there still
    /// wins.
    func apply(to environment: inout [String: String]) {
        guard self != .x1 else { return }
        environment["ROMETAL_RENDER_SCALE"] = String(rawValue)
    }
}
