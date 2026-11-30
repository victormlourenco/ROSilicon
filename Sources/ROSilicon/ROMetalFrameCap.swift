import Foundation

/// The most frames a second ROMetal lets the client draw, chosen in the
/// ROMetal settings once ROMetal is the backend.
///
/// The client draws a frame on every pass of its main loop, but its world
/// only moves on a tick of about 62.5 Hz, so on a 120 Hz display about half
/// the frames show nothing new. A cap holds the client in Present until its
/// next frame is due, saving that CPU and GPU work: cooler, quieter and
/// longer on battery, at the cost of smoothness in camera turns. Off is the
/// display's own pace, as ROMetal has always run.
enum ROMetalFrameCap: Int, CaseIterable, Identifiable, Sendable {
    // The raw values are frames a second, what ROMETAL_FRAME_CAP takes; 0 is
    // no cap.
    case off = 0
    case fps30 = 30
    case fps60 = 60
    case fps90 = 90
    case fps120 = 120

    static let `default` = ROMetalFrameCap.off

    var id: Int { rawValue }

    var menuLabel: String {
        self == .off ? Strings.menuFrameCapOff : Strings.menuFrameCapFPS(rawValue)
    }

    /// Sets `ROMETAL_FRAME_CAP`, which `rometal.so` reads, for anything but
    /// off. Set ahead of the menu's extra variables, so one written there
    /// still wins.
    func apply(to environment: inout [String: String]) {
        guard self != .off else { return }
        environment["ROMETAL_FRAME_CAP"] = String(rawValue)
    }
}
