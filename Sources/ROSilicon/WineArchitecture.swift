import Foundation

/// What the bundled Wine runtime was built for, which decides what runs the
/// 32-bit client's x86 code.
///
/// The x86_64 runtime is translated whole by Rosetta 2, with an x87 hook on
/// top. The arm64 one runs natively and hands only the client's own code to
/// FEX, an emulator inside the Wine process, so nothing of Rosetta applies to
/// it: neither the check for it nor the hooks that patch it. An app carries one
/// or the other, chosen when `build.sh` assembles it.
enum WineArchitecture: String, Sendable {
    case x86_64
    case arm64

    /// The bundled runtime's, read once: the app does not change under a
    /// running launcher.
    static let bundled = architecture(ofRuntimeAt: Paths.bundledWineRoot)

    /// The architecture named by the lock in the tree. The locks of the x86_64
    /// runtimes name none, and neither does an app without a runtime.
    static func architecture(ofRuntimeAt root: URL) -> WineArchitecture {
        guard let data = try? Data(contentsOf: root.appending(path: Paths.runtimeLock)),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let name = json["architecture"] as? String
        else { return .x86_64 }
        return WineArchitecture(rawValue: name) ?? .x86_64
    }

    var usesRosetta: Bool { self == .x86_64 }

    /// The folder in lib/wine that holds Wine's Mac side.
    var unixFolder: String {
        switch self {
        case .x86_64: "x86_64-unix"
        case .arm64: "aarch64-unix"
        }
    }

    /// The install folder in Application Support. Each architecture has its
    /// own: a prefix holds the 64-bit system DLLs of the Wine that booted it,
    /// so neither runtime can use the other's.
    var installFolder: String {
        switch self {
        case .x86_64: "ROSilicon"
        case .arm64: "ROSilicon-arm64"
        }
    }

    /// What can turn the client's Direct3D 9 into Metal with this Wine. The
    /// arm64 app carries ROMetal and no DXVK.
    var backends: [D3D9Backend] {
        switch self {
        case .x86_64: D3D9Backend.allCases
        case .arm64: [.rometal]
        }
    }

    /// Sets what the emulator reads, if there is one. FEX emulates x87's
    /// 80-bit registers in software unless told that doubles will do, and the
    /// client itself asks for less precision than that. Set beforehand, the
    /// variable is left alone.
    func configureEmulator(_ environment: inout [String: String]) {
        guard self == .arm64 else { return }
        let key = "FEX_X87REDUCEDPRECISION"
        environment[key] = environment[key] ?? "1"
    }
}
