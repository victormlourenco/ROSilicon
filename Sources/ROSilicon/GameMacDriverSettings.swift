import Foundation

/// Wine reads these values in the game process, even when the patcher
/// replaces the environment passed down by the launcher.
struct GameMacDriverSettings: Sendable {
    var commandShortcuts = true

    // Allow the green button. The game still chooses its own display mode.
    var nativeFullscreen = true

    static let fullscreenKey = "nativeFullscreen"
    static let shortcutsKey = "commandShortcuts"
    static let registryKey = #"HKCU\Software\Wine\AppDefaults\Ragexe.exe\Mac Driver"#

    static func load(from defaults: UserDefaults) -> Self {
        Self(commandShortcuts: defaults.object(forKey: shortcutsKey) as? Bool ?? true,
             nativeFullscreen: defaults.object(forKey: fullscreenKey) as? Bool ?? true)
    }

    func save(to defaults: UserDefaults) {
        defaults.set(commandShortcuts, forKey: Self.shortcutsKey)
        defaults.set(nativeFullscreen, forKey: Self.fullscreenKey)
    }

    /// Both choices are explicit and idempotent. "key" restores the bundled
    /// runtime's default Mac editing behavior without touching sibling values
    /// or another application's settings, even if the prefix has an override.
    var registryArguments: [String] {
        arguments("EditMenu", value: commandShortcuts ? "disabled" : "key")
    }

    private func arguments(_ name: String, value: String) -> [String] {
        ["reg", "add", Self.registryKey, "/v", name, "/t", "REG_SZ", "/d", value, "/f"]
    }

    typealias Run = @Sendable (URL, [String], [String: String]) async throws -> Void

    /// Use the same prefix/environment as the following game process, including
    /// a WINEPREFIX override from the advanced menu. This runs after prefix
    /// creation on Install/Repair and before every Play, so existing installs
    /// pick it up too. Tests inject a runner and never launch Wine.
    func apply(
        wine: URL,
        environment: [String: String],
        reporter: Reporter,
        supportsNativeFullscreen: Bool = Paths.supportsNativeFullscreen,
        run: Run = { wine, arguments, environment in
            try await Shell.check(wine, arguments, environment: environment)
        }
    ) async throws {
        try Task.checkCancellation()
        var registryEnvironment = environment
        registryEnvironment["WINEDEBUG"] = "-all"
        try await run(wine, registryArguments, registryEnvironment)
        try Task.checkCancellation()
        await reporter.log(commandShortcuts
            ? Strings.logCommandShortcutsOn : Strings.logCommandShortcutsOff)

        guard supportsNativeFullscreen else { return }
        try Task.checkCancellation()
        let fullscreen = arguments("ForceNativeFullscreen", value: nativeFullscreen ? "Y" : "N")
        try await run(wine, fullscreen, registryEnvironment)
        try Task.checkCancellation()
        await reporter.log(nativeFullscreen
            ? Strings.logNativeFullscreenOn : Strings.logNativeFullscreenOff)
    }
}
