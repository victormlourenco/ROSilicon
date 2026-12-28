import Foundation
import Testing
@testable import ROSilicon

@Suite(.timeLimit(.minutes(1)))
struct PathsTests {

    // MARK: - Layout

    @Test func everythingInstalledHangsOffTheRoot() {
        let paths = Paths(root: URL(filePath: "/test/root"))
        #expect(paths.prefix.path == "/test/root/wine")
        #expect(paths.driveC.path == "/test/root/wine/drive_c")
        #expect(paths.gameDir.path == "/test/root/wine/drive_c/Gravity/Ragnarok")
        #expect(paths.ragexe.path == "/test/root/wine/drive_c/Gravity/Ragnarok/Ragexe.exe")
        #expect(paths.downloads.path == "/test/root/downloads")
    }

    /// ROMetal belongs in the prefix's system folder, not beside Ragexe.exe: a
    /// reinstall of the client rewrites the game folder, and Windows searches
    /// it first, so the old location would outrank the new one.
    @Test func rometalIsLinkedIntoTheSystemFolderNotTheGameFolder() {
        let paths = Paths(root: URL(filePath: "/test/root"))
        #expect(paths.syswow64.path == "/test/root/wine/drive_c/windows/syswow64")
        #expect(paths.d3d9Link.path == "/test/root/wine/drive_c/windows/syswow64/d3d9.dll")
        #expect(paths.ddrawLink.path == "/test/root/wine/drive_c/windows/syswow64/ddraw.dll")
        #expect(paths.legacyD3D9Link.path
            == "/test/root/wine/drive_c/Gravity/Ragnarok/d3d9.dll")
    }

    /// A prefix belongs to the Wine that booted it, so this one does not
    /// install over the x86_64 versions' prefixes.
    @Test(.enabled(if: ProcessInfo.processInfo.environment["RO_ROOT"] == nil))
    func theInstallFolderIsNotTheX86Versions() {
        #expect(Paths.installRoot.lastPathComponent == "ROSilicon-arm64")
        #expect(Paths.x86InstallRoot.lastPathComponent == "ROSilicon")
    }

    /// Wine runs from inside the app bundle, so the launcher can live anywhere
    /// and nothing under the install folder is Wine's.
    @Test func wineIsReadFromTheBundleNotTheInstallFolder() {
        let paths = Paths(root: URL(filePath: "/test/root"))
        let bundled = Paths.bundledWineRoot.path
        #expect(paths.wineRoot.path == bundled)
        #expect(paths.wine.path == bundled + "/bin/wine")
        #expect(paths.wineserver.path == bundled + "/bin/wineserver")
        #expect(paths.wineTool("winecfg").path == bundled + "/bin/winecfg")
        #expect(paths.wineTool("wineconsole").path == bundled + "/bin/wineconsole")
        #expect(!paths.wine.path.hasPrefix(paths.root.path))
    }

    @Test func bundledWineRootSitsBesideTheOtherBundledTools() {
        #expect(Paths.bundledWineRoot.path == Paths.bundledTools.path + "/Wine")
        #expect(Paths.rometalDLL.path == Paths.bundledTools.path + "/rometal/d3d9.dll")
        #expect(Paths.rometalDDrawDLL.path == Paths.bundledTools.path + "/rometal/ddraw.dll")
        #expect(Paths.rometalBridgeDLL.path
            == Paths.bundledWineRoot.path + "/lib/wine/i386-windows/rometal.dll")
        #expect(Paths.steamStub.path == Paths.bundledTools.path + "/steam_stub.exe")
    }

    @Test func theDefaultClientURLIsAnHTTPSTarball() {
        #expect(Paths.defaultClientURL.scheme == "https")
        #expect(Paths.defaultClientURL.pathExtension == "tar")
    }

    // MARK: - Prefix readiness

    /// The folder existing is not proof the prefix was booted: any wine call
    /// with WINEPREFIX set creates it, and only a finished bootstrap leaves
    /// both of these behind.
    @Test func prefixCountsAsInitializedOnlyOnceBootstrapFinished() throws {
        let temp = try TemporaryDirectory()
        let paths = Paths(root: temp.url)
        #expect(!paths.prefixInitialized)

        try temp.makeDirectory("wine")
        #expect(!paths.prefixInitialized)

        try temp.write(to: "wine/system.reg")
        #expect(!paths.prefixInitialized)

        try temp.makeDirectory("wine/drive_c/windows/system32")
        #expect(!paths.prefixInitialized)

        try temp.write(to: "wine/drive_c/windows/syswow64/kernel32.dll")
        #expect(paths.prefixInitialized)
    }

    /// wineboot fills system32 seconds before it starts on syswow64, so a
    /// bootstrap killed in between leaves a prefix with a whole 64-bit Windows
    /// and no 32-bit one. The client is 32-bit: calling that ready is what sent
    /// people to "could not load kernel32.dll, status c0000135".
    @Test func aPrefixWithNo32BitWindowsIsNotReady() throws {
        let temp = try TemporaryDirectory()
        let paths = Paths(root: temp.url)
        try temp.write(to: "wine/system.reg")
        try temp.makeDirectory("wine/drive_c/windows/system32")
        try temp.makeDirectory("wine/drive_c/windows/syswow64")
        #expect(!paths.prefixInitialized, "an empty syswow64 is not a booted prefix")

        // What `prepare()` leaves behind on its own: the folder and the link,
        // neither of which is Wine's doing.
        try temp.write(to: "wine/drive_c/windows/syswow64/d3d9.dll")
        #expect(!paths.prefixInitialized)
    }

    @Test func aPrefixWithSystem32ButNoRegistryIsIncomplete() throws {
        let temp = try TemporaryDirectory()
        try temp.makeDirectory("wine/drive_c/windows/system32")
        #expect(!Paths(root: temp.url).prefixInitialized)
    }

    // MARK: - The install folder

    @Test func createRootIsSafeToRepeatAndReturnsTheFolder() throws {
        let temp = try TemporaryDirectory()
        let root = temp.url.appending(path: "nested/install")
        let paths = Paths(root: root)

        #expect(try paths.createRoot() == root)
        #expect(FileManager.default.fileExists(atPath: root.path))
        try temp.write(Data("keep".utf8), to: "nested/install/marker")

        #expect(try paths.createRoot() == root)
        #expect(FileManager.default.fileExists(atPath: root.appending(path: "marker").path))
    }

    // MARK: - The Wine environment

    @Test func wineEnvironmentPointsEveryWineVariableAtThisInstall() {
        let paths = Paths(root: URL(filePath: "/test/root"))
        let environment = paths.wineEnvironment()
        #expect(environment["WINEPREFIX"] == paths.prefix.path)
        #expect(environment["WINELOADER"] == paths.wine.path)
        #expect(environment["WINESERVER"] == paths.wineserver.path)
    }

    @Test func wineEnvironmentPutsWinesBinFirstOnPath() {
        let paths = Paths(root: URL(filePath: "/test/root"))
        let inherited = ProcessInfo.processInfo.environment["PATH"] ?? "/usr/bin:/bin"
        let path = paths.wineEnvironment()["PATH"]
        #expect(path == paths.wineRoot.appending(path: "bin").path + ":" + inherited)
    }

    /// The launcher's own variables are added to the process environment, not
    /// substituted for it, so the child keeps HOME and the rest.
    @Test func wineEnvironmentInheritsTheRestOfTheProcessEnvironment() {
        let environment = Paths(root: URL(filePath: "/test/root")).wineEnvironment()
        for (name, value) in ProcessInfo.processInfo.environment
        where !["WINEPREFIX", "WINELOADER", "WINESERVER", "PATH"].contains(name) {
            #expect(environment[name] == value)
        }
    }

    /// A value set beforehand stands: FEX's precise x87 is one variable away.
    @Test func fexComputesX87InDoublesUnlessToldOtherwise() {
        let chosen = ProcessInfo.processInfo.environment["FEX_X87REDUCEDPRECISION"]
        let environment = Paths(root: URL(filePath: "/test/root")).wineEnvironment()
        #expect(environment["FEX_X87REDUCEDPRECISION"] == chosen ?? "1")
    }

    // MARK: - Errors

    /// The message itself is checked against the shipped strings file in
    /// `LocalizationTests`; outside the app bundle there is no strings table
    /// to look one up in, so all this can say is that a description exists.
    @Test func aMissingBundledToolDescribesItself() throws {
        let error = BundledToolsError.missing("d3d9.dll", URL(filePath: "/test/Resources"))
        #expect(!(try #require(error.errorDescription)).isEmpty)
    }
}
