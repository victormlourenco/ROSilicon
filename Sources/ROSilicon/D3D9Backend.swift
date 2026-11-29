import Foundation

/// What turns the client's Direct3D 9 into Metal, chosen behind ⌥.
///
/// DXVK is the one the launcher has always shipped: D3D9 to Vulkan, and a
/// Vulkan driver — MoltenVK or KosmicKrisp, see ``VulkanDriver`` — from there
/// to Metal. ROMetal is the alternative, built in this repository
/// (`Renderer/`, see docs/rometal.md): a Direct3D 9 written for this client
/// alone — the fixed-function pipeline, thousands of `DrawPrimitiveUP`
/// sprites — that records the frame and hands it to Metal in one call, with
/// no Vulkan and no shader compiler in between.
///
/// Where ``VulkanDriver`` only has to name a manifest, this one decides which
/// `d3d9.dll` the prefix links and where Wine looks for builtins, so picking
/// ROMetal takes the Vulkan driver out of the picture entirely.
enum D3D9Backend: String, CaseIterable, Identifiable, Sendable {
    // The raw values are what RO_D3D9_BACKEND takes, and what the launcher's
    // preferences remember.
    case dxvk
    case rometal

    /// DXVK, until ROMetal has been played on: it is the stack the client is
    /// known to run on. The menu is how ROMetal gets tried.
    static let `default` = D3D9Backend.dxvk

    /// Names a backend outright, ahead of the menu's choice, for comparing
    /// the two from a terminal.
    static let overrideKey = "RO_D3D9_BACKEND"

    /// What `RO_D3D9_BACKEND` asks for, nil when it is unset or names
    /// neither. Read once: the launcher's environment does not change under
    /// it.
    static let override = ProcessInfo.processInfo.environment[overrideKey]
        .flatMap { D3D9Backend(rawValue: $0.lowercased()) }

    /// Whether the app was built with ROMetal at all.
    ///
    /// It is an optional build product: `build.sh` stages it only when
    /// `make rometal` has been run, so an app built without it has one
    /// backend. Both halves have to be there — the PE `d3d9.dll` the prefix
    /// links, and the `rometal.so` unixlib it reaches Metal through — because
    /// a `d3d9.dll` whose bridge is missing has no Direct3D to offer.
    static var isROMetalBundled: Bool {
        let fm = FileManager.default
        return fm.fileExists(atPath: Paths.rometalDLL.path)
            && fm.fileExists(atPath: Paths.rometalUnixlib.path)
    }

    /// What the choice amounts to in this app — DXVK whatever the preferences
    /// remember when ROMetal was not built in, and `RO_D3D9_BACKEND` ahead of
    /// both. What rules ROMetal out is the build, not the Mac.
    ///
    /// Every run resolves the backend here, so this is the one place that has
    /// to hold for no client to be handed a `d3d9.dll` that is not there.
    var asShipped: D3D9Backend {
        let requested = Self.override ?? self
        guard requested == .rometal else { return requested }
        return Self.isROMetalBundled ? .rometal : .default
    }

    var id: String { rawValue }

    /// How the log names it.
    var label: String {
        switch self {
        case .dxvk: "DXVK"
        case .rometal: "ROMetal"
        }
    }

    var menuLabel: String {
        switch self {
        case .dxvk: Strings.menuD3D9BackendDXVK
        case .rometal: Strings.menuD3D9BackendROMetal
        }
    }

    /// Whether DXVK is in the picture, which is what decides whether naming a
    /// Vulkan driver means anything: ROMetal never loads one.
    var usesVulkan: Bool { self == .dxvk }

    /// What `WINEDLLOVERRIDES` has to say for this backend: `d3d9=n,b`, the
    /// native-first override that gets the linked DLL loaded in place of
    /// Wine's own D3D9, for both. ROMetal's bridge, `rometal.dll`, needs no
    /// override: no Wine carries one, so the builtin `build.sh` put in the
    /// bundled tree is the only one there is.
    var dllOverrides: String { "d3d9=n,b" }
}
