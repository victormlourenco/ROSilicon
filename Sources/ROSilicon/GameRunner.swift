import Foundation

enum RunError: LocalizedError {
    case missingWine(URL)
    case missingFile(String, URL)
    case gameNotInstalled(URL)
    case exited(Int32)

    var errorDescription: String? {
        switch self {
        case .missingWine(let url): Strings.errorMissingWine(url.path)
        case .missingFile(let what, let url): Strings.errorMissingFile(what, url.path)
        case .gameNotInstalled(let url): Strings.errorGameNotInstalled(url.path)
        case .exited(let status): Strings.errorGameExited(status)
        }
    }
}

/// Wine's own tools, offered behind ⌥ for poking at the prefix by hand.
enum WineTool: Sendable {
    case winecfg
    case commandPrompt

    /// The loader in Wine's bin/ that starts it. cmd.exe goes through
    /// wineconsole because it needs a console window drawn for it, and a
    /// launcher started from Finder has no terminal to inherit.
    var executable: String {
        switch self {
        case .winecfg: "winecfg"
        case .commandPrompt: "wineconsole"
        }
    }

    var arguments: [String] {
        switch self {
        case .winecfg: []
        case .commandPrompt: ["cmd"]
        }
    }

    /// What the log calls it, untranslated: these are program names.
    var label: String {
        switch self {
        case .winecfg: "winecfg"
        case .commandPrompt: "cmd.exe"
        }
    }
}

/// Launches the client the way Run.command does.
struct GameRunner: Sendable {
    let paths: Paths
    let reporter: Reporter
    /// Draws Metal's frame-rate overlay on top of the client. Off unless
    /// someone turned it on in the menu; quitting never needs it.
    var metalHUD = false
    /// Wine's debug channels and any extra variables set from the menu.
    /// Untouched by default, which is the launcher's own quiet environment.
    var options = LaunchOptions()
    var keyboard = GameKeyboardSettings()
    /// The resolution ROMetal draws at.
    var renderScale = ROMetalRenderScale.default
    /// Whether ROMetal anti-aliases the world.
    var antiAliasing = ROMetalAntiAliasing.default
    /// Whether ROMetal upscales sprites.
    var sprites = ROMetalSpriteUpscaler.default
    /// The most frames a second ROMetal draws.
    var frameCap = ROMetalFrameCap.default

    /// The native-first overrides that get ROMetal's linked DLLs loaded in
    /// place of Wine's own: Direct3D 9, and DirectDraw for when the client's
    /// graphics settings pick its DirectX 7 renderer. ROMetal's bridge,
    /// `rometal.dll`, needs none: no Wine carries one, so the builtin
    /// `build.sh` put in the bundled tree is the only one there is.
    static let dllOverrides = "d3d9=n,b;ddraw=n,b"

    /// Shuts down everything in the prefix. Wine's own way of doing it, so a
    /// hung client goes down with it rather than being orphaned.
    func quit() async {
        var environment = paths.wineEnvironment()
        environment["WINEDEBUG"] = "-all"
        _ = try? await Shell.run(paths.wineserver, ["-k"], environment: environment)
    }

    /// Opens one of Wine's tools against the prefix, in a window of its own.
    ///
    /// Unlike playing, this needs neither the client nor the bundled DLLs, so
    /// it stays available on a half-finished install — which is when it is
    /// most useful. An uninitialized prefix gets bootstrapped on the way, the
    /// same as any other wine invocation would do.
    func open(_ tool: WineTool) async throws {
        guard FileManager.default.isExecutableFile(atPath: paths.wine.path) else {
            throw RunError.missingWine(paths.wine)
        }
        let executable = paths.wineTool(tool.executable)
        guard FileManager.default.isExecutableFile(atPath: executable.path) else {
            throw RunError.missingFile(tool.executable, executable)
        }

        var environment = paths.wineEnvironment()
        await applyOptions(to: &environment)
        await reporter.log(Strings.logOpeningTool(tool.label))
        // Nothing is logged on success: winecfg blocks until its window is
        // closed, while wineconsole returns the moment it has handed the
        // console off, so "closed" would be a lie for one of the two.
        let status = try await Shell.run(
            executable, tool.arguments, environment: environment
        ) { line in await reporter.log(line) }
        if status != 0 {
            await reporter.log(Strings.logToolExited(tool.label, status))
        }
    }

    func play() async throws {
        let steamExe = try prepare()

        var environment = paths.wineEnvironment()
        environment["WINEDLLOVERRIDES"] = Self.dllOverrides
        if renderScale != .x1 {
            renderScale.apply(to: &environment)
            await reporter.log(Strings.logRenderScale(renderScale.rawValue))
        }
        if antiAliasing != .off {
            antiAliasing.apply(to: &environment)
            await reporter.log(Strings.logAntiAliasingFXAA)
        }
        if frameCap != .off {
            frameCap.apply(to: &environment)
            await reporter.log(Strings.logFrameCap(frameCap.rawValue))
        }
        // At 1× there are no pixels to show finer sprites in, so the menu
        // greys the choice out there and it is not applied.
        if sprites != .off, renderScale != .x1 {
            sprites.apply(to: &environment)
            await reporter.log(Strings.logSprites(sprites.label))
        }
        if metalHUD {
            environment["MTL_HUD_ENABLED"] = "1"
            await reporter.log(Strings.logMetalHUD)
        }
        await applyOptions(to: &environment)

        try await keyboard.apply(wine: paths.wine, environment: environment, reporter: reporter)

        await reporter.step(Strings.stepRunning)
        await reporter.log(Strings.logLaunching)
        // The client is started through steam.exe because it expects a Steam
        // process to be present.
        let status = try await Shell.run(
            paths.wine, [steamExe.path], environment: environment
        ) { line in await reporter.log(line) }

        if Task.isCancelled { throw CancellationError() }
        guard status == 0 else { throw RunError.exited(status) }
        await reporter.log(Strings.logExitedNormally)
    }

    /// Sets Wine's debug channels and the extra variables, last so they take
    /// precedence over everything the launcher chose itself. What is not the
    /// default gets logged, so a run started with unusual settings says so.
    private func applyOptions(to environment: inout [String: String]) async {
        let extras = options.apply(to: &environment)
        if options.wineDebugValue != LaunchOptions.defaultWineDebug {
            await reporter.log(Strings.logWineDebug(options.wineDebugValue))
        }
        if !extras.isEmpty {
            await reporter.log(Strings.logExtraEnvironment(extras.joined(separator: ", ")))
        }
    }

    /// Checks the pieces are in place and links ROMetal and the Steam stub,
    /// both inside the app, into the prefix: ROMetal into its syswow64, the
    /// stub into drive_c. The links are checked every launch, so one left
    /// pointing at an app that has since moved is replaced rather than
    /// followed. Returns the path of steam.exe inside drive_c.
    @discardableResult
    func prepare() throws -> URL {
        guard FileManager.default.isExecutableFile(atPath: paths.wine.path) else {
            throw RunError.missingWine(paths.wine)
        }
        for dll in [Paths.rometalDLL, Paths.rometalDDrawDLL]
        where !FileManager.default.fileExists(atPath: dll.path) {
            throw RunError.missingFile(dll.lastPathComponent, dll)
        }
        guard FileManager.default.fileExists(atPath: Paths.steamStub.path) else {
            throw RunError.missingFile("steam_stub.exe", Paths.steamStub)
        }
        guard FileManager.default.fileExists(atPath: paths.gameDir.path) else {
            throw RunError.gameNotInstalled(paths.gameDir)
        }

        let steamExe = paths.driveC.appending(path: "steam.exe")
        // A prefix booted by an older Wine, or one still being bootstrapped,
        // may not have the folder yet; the link is what has to be there.
        try FileManager.default.createDirectory(
            at: paths.syswow64, withIntermediateDirectories: true)
        try Self.link(Paths.rometalDLL, at: paths.d3d9Link)
        // After the new link, never before: between the two there is always a
        // d3d9.dll for a client that happens to be starting.
        Self.removeStaleLink(at: paths.legacyD3D9Link)
        // ROMetal's d3d9.dll loads its bridge by name, and Wine only finds a
        // builtin by name when the system folder has a file for it — the
        // placeholders wineboot writes for its own, which a prefix made
        // before the bridge existed does not have. The link is that file:
        // Wine sees the builtin marker and loads the real one, unixlib and
        // all, from the bundled tree.
        try Self.link(Paths.rometalBridgeDLL, at: paths.rometalBridgeLink)
        // Over the placeholder wineboot wrote for Wine's own DirectDraw.
        try Self.link(Paths.rometalDDrawDLL, at: paths.ddrawLink)
        try Self.link(Paths.steamStub, at: steamExe)
        return steamExe
    }

    /// Clears the link older versions put beside Ragexe.exe. The game folder
    /// is searched before syswow64, so one left there would go on deciding
    /// which d3d9.dll the client loads. Only a symlink is removed: a real DLL
    /// there was put there by hand and is not the launcher's to delete.
    static func removeStaleLink(at location: URL) {
        let fm = FileManager.default
        guard (try? fm.destinationOfSymbolicLink(atPath: location.path)) != nil else { return }
        try? fm.removeItem(at: location)
    }

    /// `ln -sfn`: replace whatever is there with a symlink — unless it already
    /// is that symlink. A client started beside a running one must not find
    /// d3d9.dll missing because the second launch was busy rewriting it.
    static func link(_ target: URL, at location: URL) throws {
        let fm = FileManager.default
        if (try? fm.destinationOfSymbolicLink(atPath: location.path)) == target.path { return }
        if (try? location.checkResourceIsReachable()) == true
            || (try? fm.attributesOfItem(atPath: location.path)) != nil {
            try fm.removeItem(at: location)
        }
        try fm.createSymbolicLink(at: location, withDestinationURL: target)
    }
}
