import Foundation
import Testing
@testable import ROSilicon

struct WineArchitectureTests {
    private func root() throws -> URL {
        let url = FileManager.default.temporaryDirectory.appending(path: "arch-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: url, withIntermediateDirectories: true)
        return url
    }

    private func write(_ text: String, to url: URL) throws {
        try FileManager.default.createDirectory(
            at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try Data(text.utf8).write(to: url)
    }

    /// The published x86_64 runtimes carry locks that name no architecture.
    @Test(arguments: [
        (#"{"architecture": "arm64"}"#, WineArchitecture.arm64),
        (#"{"runtimeRevision": 22}"#, .x86_64),
        (#"{"architecture": "riscv"}"#, .x86_64),
        ("not json", .x86_64),
    ])
    func theLockNamesTheArchitecture(lock: String, expected: WineArchitecture) throws {
        let root = try root()
        defer { try? FileManager.default.removeItem(at: root) }
        try write(lock, to: root.appending(path: Paths.runtimeLock))
        #expect(WineArchitecture.architecture(ofRuntimeAt: root) == expected)
    }

    /// A prefix belongs to the Wine that booted it.
    @Test func eachArchitectureInstallsInAFolderOfItsOwn() {
        #expect(Paths.defaultInstallRoot(for: .x86_64).lastPathComponent == "ROSilicon")
        #expect(Paths.defaultInstallRoot(for: .arm64).lastPathComponent == "ROSilicon-arm64")
    }

    /// The arm64 app has no DXVK, so nothing may lead a run to it: not a
    /// remembered choice, not RO_D3D9_BACKEND, not a missing ROMetal.
    @Test func arm64RunsROMetalWhateverWasAskedFor() {
        #expect(WineArchitecture.arm64.backends == [.rometal])
        for requested in D3D9Backend.allCases {
            for bundled in [true, false] {
                #expect(D3D9Backend.resolve(requested, for: .arm64, rometalBundled: bundled) == .rometal)
            }
        }
        #expect(D3D9Backend.resolve(.dxvk, for: .x86_64, rometalBundled: true) == .dxvk)
        #expect(D3D9Backend.resolve(.rometal, for: .x86_64, rometalBundled: false) == .dxvk)
    }

    @Test func arm64NeedsNeitherDXVKNorAHook() {
        #expect(Paths.bundledToolNames(for: .arm64) == ["rometal/d3d9.dll", "steam_stub.exe"])
        #expect(Paths.bundledToolNames(for: .x86_64) == ["d3d9.dll", "steam_stub.exe", "x87sidecar"])
    }

    @Test func onlyArm64ConfiguresTheEmulatorAndAChosenValueStands() {
        var environment: [String: String] = [:]
        WineArchitecture.x86_64.configureEmulator(&environment)
        #expect(environment.isEmpty)
        WineArchitecture.arm64.configureEmulator(&environment)
        #expect(environment == ["FEX_X87REDUCEDPRECISION": "1"])
        environment = ["FEX_X87REDUCEDPRECISION": "0"]
        WineArchitecture.arm64.configureEmulator(&environment)
        #expect(environment == ["FEX_X87REDUCEDPRECISION": "0"])
    }

    @Test func theClientIsCopiedFromTheOtherInstallAndTheOriginalStays() async throws {
        let root = try root()
        defer { try? FileManager.default.removeItem(at: root) }
        let old = Paths(root: root.appending(path: "old")), new = Paths(root: root.appending(path: "new"))
        let installer = Installer(paths: new, reporter: .silent)
        #expect(try await installer.copyClient(from: old) == false)

        try write("client", to: old.ragexe)
        #expect(try await installer.copyClient(from: old))
        #expect(try String(contentsOf: new.ragexe, encoding: .utf8) == "client")
        #expect(FileManager.default.fileExists(atPath: old.ragexe.path))
        #expect(try await installer.copyClient(from: new) == false)
    }

    /// Files someone left in the game folder are not the copy's to replace.
    @Test func aGameFolderWithSomethingInItIsLeftAlone() async throws {
        let root = try root()
        defer { try? FileManager.default.removeItem(at: root) }
        let old = Paths(root: root.appending(path: "old")), new = Paths(root: root.appending(path: "new"))
        try write("client", to: old.ragexe)
        let kept = new.gameDir.appending(path: "ScreenShot/one.jpg")
        try write("mine", to: kept)
        #expect(try await Installer(paths: new, reporter: .silent).copyClient(from: old) == false)
        #expect(FileManager.default.fileExists(atPath: kept.path))
        #expect(!FileManager.default.fileExists(atPath: new.ragexe.path))
    }
}
