import Foundation

/// What turns the client's Direct3D 9 into Metal, chosen behind ⌥.
///
/// ROMetal, the default, is built in this repository
/// (`Renderer/`, see Renderer/docs): a Direct3D 9 written for this client
/// alone — the fixed-function pipeline, thousands of `DrawPrimitiveUP`
/// sprites — that records the frame and hands it to Metal in one call, with
/// no Vulkan and no shader compiler in between. DXVK is the alternative, and
/// what the launcher shipped before: D3D9 to Vulkan, and a Vulkan driver —
/// MoltenVK or KosmicKrisp, see ``VulkanDriver`` — from there to Metal.
///
/// Where ``VulkanDriver`` only has to name a manifest, this one decides which
/// `d3d9.dll` the prefix links and where Wine looks for builtins, so picking
/// ROMetal takes the Vulkan driver out of the picture entirely.
enum D3D9Backend: String, CaseIterable, Identifiable, Sendable {
    // The raw values are what RO_D3D9_BACKEND takes, and what the launcher's
    // preferences remember.
    case dxvk
    case rometal

    /// ROMetal, where the app was built with it: written for this client,
    /// straight onto Metal, and it runs both of the client's renderers
    /// (DirectX 9 and DirectX 7). DXVK stays behind ⌥ as the alternative,
    /// and is what an app without ROMetal runs (see `asShipped`).
    static let `default` = D3D9Backend.rometal

    /// What runs when ROMetal cannot: DXVK, which every x86_64 build ships.
    static let fallback = D3D9Backend.dxvk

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

    /// What the choice amounts to in this app — DXVK, the fallback, whatever
    /// the preferences remember when ROMetal was not built in, and `RO_D3D9_BACKEND` ahead of
    /// both. What rules ROMetal out is the build, not the Mac.
    ///
    /// Every run resolves the backend here, so this is the one place that has
    /// to hold for no client to be handed a `d3d9.dll` that is not there.
    var asShipped: D3D9Backend {
        Self.resolve(Self.override ?? self, for: .bundled, rometalBundled: Self.isROMetalBundled)
    }

    /// `asShipped`, pure, so a test can ask about an app it is not running in.
    /// With the arm64 Wine the answer is ROMetal whatever was asked for: there
    /// is no DXVK in that app, so one built without ROMetal has to fail naming
    /// the file it lacks rather than fall back.
    static func resolve(_ requested: D3D9Backend, for architecture: WineArchitecture,
                        rometalBundled: Bool) -> D3D9Backend {
        guard architecture.backends.contains(.dxvk) else { return .rometal }
        guard requested == .rometal else { return requested }
        return rometalBundled ? .rometal : .fallback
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

    /// The Vulkan loader variables this backend wants changed, applied on
    /// top of `Paths.wineEnvironment`, which names a driver for every run.
    ///
    /// ROMetal needs no Vulkan at all, but Wine still loads a driver for its
    /// own reasons — enumerating the GPU behind Wine's DirectDraw, when an
    /// app without ROMetal's runs, for one — and starting MoltenVK there buys
    /// nothing. So a ROMetal run tells
    /// the loader to load no driver, rather than only unnaming one: with no
    /// driver named, the loader would go looking in its default places and
    /// could find a system-installed one. Wine's DirectDraw and adapter
    /// queries work without one. DXVK's runs are left as they are.
    func adjustVulkanEnvironment(_ environment: inout [String: String]) {
        guard !usesVulkan else { return }
        for key in ["VK_DRIVER_FILES"] + VulkanDriver.inheritedKeys { environment[key] = nil }
        environment["VK_LOADER_DRIVERS_DISABLE"] = "*"
    }

    /// Whether this ROMetal also carries its DirectDraw, `ddraw.dll`: what
    /// the client's DirectX 7 renderer runs on. Every ROMetal build stages
    /// one; an app assembled from an older staging has none, and its
    /// DirectX 7 renderer stays on Wine's.
    static var isROMetalDDrawBundled: Bool {
        FileManager.default.fileExists(atPath: Paths.rometalDDrawDLL.path)
    }

    /// What `WINEDLLOVERRIDES` has to say for this backend: `d3d9=n,b`, the
    /// native-first override that gets the linked DLL loaded in place of
    /// Wine's own D3D9, for both. ROMetal adds `ddraw=n,b` for its DirectDraw,
    /// which the client's DirectX 7 renderer uses instead of its Direct3D 9
    /// when its graphics settings say so. ROMetal's bridge, `rometal.dll`,
    /// needs no override: no Wine carries one, so the builtin `build.sh` put
    /// in the bundled tree is the only one there is.
    var dllOverrides: String {
        self == .rometal && Self.isROMetalDDrawBundled ? "d3d9=n,b;ddraw=n,b" : "d3d9=n,b"
    }
}
