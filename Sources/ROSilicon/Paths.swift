import Foundation

enum BundledToolsError: LocalizedError {
    case missing(String, URL)

    var errorDescription: String? {
        switch self {
        case .missing(let name, let folder):
            Strings.errorBundledToolMissing(name, folder.path)
        }
    }
}

/// Every path and pinned version the launcher needs.
///
/// `root` is where the launcher installs, under ~/Library/Application
/// Support/ROSilicon: a prefix per profile, each with its own game, and
/// `profile` is the one every prefix path below points into. Wine
/// is not among them — it runs from inside the app bundle, which also carries
/// ROMetal and the Steam stub, so the launcher downloads nothing but the game
/// client and can live anywhere, /Applications included.
struct Paths: Sendable {
    static let defaultClientURL = URL(string:
        "https://ro1patch.gnjoylatam.com/LIVE/client/LATAM_RO1_Live_20260601_091136.tar")!

    let root: URL
    /// Whose prefix `prefix`, `driveC` and the game folder are.
    let profile: Profile

    init(root: URL, profile: Profile = .default) {
        self.root = root
        self.profile = profile
    }

    /// Wine runs where it lies, inside the app bundle. Nothing writes to it, so
    /// the tree under the signature is never touched after the build.
    var wineRoot: URL { Self.bundledWineRoot }
    var wine: URL { wineRoot.appending(path: "bin/wine") }
    var wineserver: URL { wineRoot.appending(path: "bin/wineserver") }

    /// One of Wine's own tools beside `wine` itself, e.g. winecfg.
    func wineTool(_ name: String) -> URL { wineRoot.appending(path: "bin/" + name) }

    /// `wine/` for the default profile, `profiles/<name>/` for the rest.
    var prefix: URL { root.appending(path: profile.folder) }
    var driveC: URL { prefix.appending(path: "drive_c") }
    var gameDir: URL { driveC.appending(path: "Gravity/Ragnarok") }
    var ragexe: URL { gameDir.appending(path: "Ragexe.exe") }

    /// Wine's folder for 32-bit system DLLs, where a 32-bit program looks for
    /// d3d9.dll once its own folder holds none.
    var syswow64: URL { driveC.appending(path: "windows/syswow64") }

    /// Where ROMetal's Direct3D 9 is linked into the prefix: the system folder
    /// rather than the game's, so it is not something a reinstall of the client
    /// can drop and every 32-bit program in the prefix sees the same one.
    var d3d9Link: URL { syswow64.appending(path: "d3d9.dll") }

    /// Where ROMetal's bridge is linked into the prefix, so Wine can find the
    /// builtin by name; see `GameRunner.prepare()`.
    var rometalBridgeLink: URL { syswow64.appending(path: "rometal.dll") }

    /// Where ROMetal's DirectDraw is linked into the prefix, over the
    /// placeholder wineboot wrote for Wine's own; see `GameRunner.prepare()`.
    var ddrawLink: URL { syswow64.appending(path: "ddraw.dll") }

    /// Where versions up to 0.2.0 put a d3d9.dll link, beside Ragexe.exe. It
    /// comes along when the client is copied from such an install, and Windows
    /// searches the program's own folder first, so it would be the d3d9.dll
    /// the client loads; `prepare()` clears it.
    var legacyD3D9Link: URL { gameDir.appending(path: "d3d9.dll") }

    /// Wine's stamp saying the prefix is as new as the runtime that booted
    /// it. wineboot compares it against wine.inf and skips the install that
    /// fills drive_c when the two agree — so a prefix that is stamped but
    /// half-filled can only be repaired by dropping this first.
    var prefixUpdateStamp: URL { prefix.appending(path: ".update-timestamp") }

    /// True when the prefix has actually been booted, not merely created.
    ///
    /// Any wine invocation with WINEPREFIX set bootstraps the prefix, so the
    /// folder existing is not proof it is complete. The 32-bit kernel32 is
    /// what makes the third check worth its cost: wineboot fills system32
    /// seconds before it starts on syswow64, and a bootstrap killed in
    /// between — a logout, a crash, a full disk — leaves a whole 64-bit
    /// Windows with nothing to run a 32-bit program under. The client is
    /// 32-bit, so such a prefix passed the first two checks, called itself
    /// ready, and died with "could not load kernel32.dll, status c0000135".
    var prefixInitialized: Bool {
        let fm = FileManager.default
        return fm.fileExists(atPath: prefix.appending(path: "system.reg").path)
            && fm.fileExists(atPath: driveC.appending(path: "windows/system32").path)
            && fm.fileExists(atPath: syswow64.appending(path: "kernel32.dll").path)
    }

    /// Where the app keeps everything it ships with: the Wine runtime,
    /// ROMetal and the Steam stub.
    ///
    /// Normally the app's own Resources/. `RO_TOOLS` points somewhere else when
    /// the code runs outside a bundle, as it does under `swift run`.
    static let bundledTools: URL = {
        if let override = ProcessInfo.processInfo.environment["RO_TOOLS"] {
            return URL(filePath: override).standardizedFileURL
        }
        return Bundle.main.resourceURL ?? Bundle.main.bundleURL
    }()

    /// The Wine runtime inside the app bundle, put there by `build.sh`.
    static var bundledWineRoot: URL { bundledTools.appending(path: "Wine") }

    /// The Steam stub and ROMetal are read where they lie in the app. The
    /// prefix links to them rather than holding copies — ROMetal into
    /// `syswow64`, the stub into drive_c; `prepare()` checks those links on
    /// every launch, so they follow the app when it moves.
    static var steamStub: URL { bundledTools.appending(path: "steam_stub.exe") }

    /// Where `build.sh` stages ROMetal, the renderer (`Renderer/`): the
    /// client's Direct3D 9 and Direct3D 7 straight onto Metal.
    static var rometalFolder: URL { bundledTools.appending(path: "rometal") }

    static var rometalDLL: URL { rometalFolder.appending(path: "d3d9.dll") }

    /// DirectDraw 7 and Direct3D 7, for when the client's own settings pick
    /// its DirectX 7 renderer.
    static var rometalDDrawDLL: URL { rometalFolder.appending(path: "ddraw.dll") }

    /// ROMetal's bridge, inside the bundled Wine tree with the unixlib it
    /// reaches Metal through, `aarch64-unix/rometal.so`. `build.sh` puts both
    /// there before the bundle is signed, since Wine looks for builtins in its
    /// own lib/wine in every process — including the client, which the
    /// launcher's environment does not reach.
    static var rometalBridgeDLL: URL {
        bundledWineRoot.appending(path: "lib/wine/i386-windows/rometal.dll")
    }

    static let bundledToolNames = ["rometal/d3d9.dll", "rometal/ddraw.dll", "steam_stub.exe"]

    /// Everything the app must carry for an install to be possible. Throws
    /// naming the first one missing, which means a build that left it out.
    static func verifyBundledTools() throws {
        for name in bundledToolNames {
            let url = bundledTools.appending(path: name)
            guard FileManager.default.fileExists(atPath: url.path) else {
                throw BundledToolsError.missing(name, bundledTools)
            }
        }
    }

    var downloads: URL { root.appending(path: "downloads") }

    /// The lock the build embeds in the runtime, relative to its root.
    static let runtimeLock = "share/wowsilicon/runtime-lock.json"

    /// How the bundled runtime names itself, e.g. "11.13 (r16)", read from the
    /// lock the build embeds in the tree. nil when the app was built without a
    /// runtime, or the lock cannot be read.
    static var bundledWineVersion: String? {
        let lock = bundledWineRoot.appending(path: runtimeLock)
        guard let data = try? Data(contentsOf: lock),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let wine = (json["wine"] as? [String: Any])?["version"] as? String
        else { return nil }
        guard let revision = json["runtimeRevision"] as? Int else { return wine }
        return "\(wine) (r\(revision))"
    }

    /// Environment shared by every Wine invocation — the Swift side of `wine_env`.
    func wineEnvironment() -> [String: String] {
        var env = ProcessInfo.processInfo.environment
        env["WINEPREFIX"] = prefix.path
        env["WINELOADER"] = wine.path
        env["WINESERVER"] = wineserver.path
        // FEX, which runs the client's x86 code inside Wine, emulates x87's
        // 80-bit registers in software unless told that doubles will do, and
        // the client itself asks for less precision than that.
        env["FEX_X87REDUCEDPRECISION"] = env["FEX_X87REDUCEDPRECISION"] ?? "1"
        // msync: events, mutexes and semaphores wait on Mach primitives in
        // process instead of a round trip to the wineserver. Set for every
        // wine, because a server and its clients must agree on it. WINEMSYNC=0
        // in the launcher's own environment turns it off, for telling an msync
        // bug from the game's.
        env["WINEMSYNC"] = env["WINEMSYNC"] ?? "1"
        env["PATH"] = wineRoot.appending(path: "bin").path + ":" + (env["PATH"] ?? "/usr/bin:/bin")
        return env
    }

    /// Where the launcher installs, by default
    /// ~/Library/Application Support/ROSilicon-arm64. `RO_ROOT` overrides it.
    static var installRoot: URL {
        if let override = ProcessInfo.processInfo.environment["RO_ROOT"] {
            return URL(filePath: override).standardizedFileURL
        }
        return applicationSupport.appending(path: "ROSilicon-arm64")
    }

    /// Where the versions with the x86_64 Wine installed. A prefix holds the
    /// 64-bit system DLLs of the Wine that booted it, so this Wine cannot use
    /// those; the client inside one is only copied out, never written to.
    static var x86InstallRoot: URL { applicationSupport.appending(path: "ROSilicon") }

    private static var applicationSupport: URL {
        FileManager.default.urls(
            for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(filePath: NSHomeDirectory()).appending(path: "Library/Application Support")
    }

    static func locateRoot(profile: Profile = .default) -> Paths {
        Paths(root: installRoot, profile: profile)
    }

    /// Creates the install folder. Called before installing and before showing
    /// the folder in Finder, so neither ever faces a missing directory.
    @discardableResult
    func createRoot() throws -> URL {
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        return root
    }

}
