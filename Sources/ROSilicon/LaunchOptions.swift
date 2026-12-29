import Foundation

/// The bits of the launch environment someone can bend by hand from the ⌥
/// menu: Wine's debug channels, and any other variables they want the game
/// started with.
///
/// Both are carried as the text that was typed, so the sheet hands back
/// exactly what went in; the parsing happens here, on the way to the process.
struct LaunchOptions: Sendable {
    /// What `WINEDEBUG` is set to. Empty means the launcher's own default.
    var wineDebug = ""
    /// `NAME=value` pairs separated by `;`, as typed.
    var extraEnvironment = ""

    /// Wine says nothing unless asked to: the client is chatty enough that its
    /// fixme lines would drown everything else in the log.
    static let defaultWineDebug = "-all"

    /// Only a launch argument such as `-metalHUD YES` can start with the
    /// overlay enabled. Older builds saved the menu toggle in preferences.
    static func initialMetalHUD(in defaults: UserDefaults = .standard) -> Bool {
        let arguments = defaults.volatileDomain(forName: UserDefaults.argumentDomain)
        return (arguments["metalHUD"] as? NSString)?.boolValue == true
    }

    var wineDebugValue: String {
        let trimmed = wineDebug.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? Self.defaultWineDebug : trimmed
    }

    /// The extra variables, parsed. An entry with nothing before its first `=`
    /// is dropped rather than guessed at, and only that first `=` splits, so a
    /// value may contain more of them.
    var extraVariables: [String: String] {
        var variables: [String: String] = [:]
        for entry in extraEnvironment.split(separator: ";") {
            let parts = entry.split(separator: "=", maxSplits: 1)
            guard parts.count == 2 else { continue }
            let name = parts[0].trimmingCharacters(in: .whitespacesAndNewlines)
            guard !name.isEmpty else { continue }
            variables[name] = parts[1].trimmingCharacters(in: .whitespacesAndNewlines)
        }
        return variables
    }

    /// Applies both to an environment on its way to a process, and returns the
    /// extra variables as `NAME=value` for the log.
    ///
    /// Extra variables can override Wine settings. The overlay follows the
    /// session toggle even when the environment or the sheet contains an old value.
    @discardableResult
    func apply(to environment: inout [String: String], metalHUD: Bool = false) -> [String] {
        environment["WINEDEBUG"] = wineDebugValue
        environment["MTL_HUD_ENABLED"] = metalHUD ? "1" : nil
        var extras = extraVariables
        extras.removeValue(forKey: "MTL_HUD_ENABLED")
        for (name, value) in extras { environment[name] = value }
        return extras.sorted { $0.key < $1.key }.map { "\($0.key)=\($0.value)" }
    }
}
