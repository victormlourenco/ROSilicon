import Foundation
import Testing
@testable import ROSilicon

@Suite(.timeLimit(.minutes(1)))
struct GameMacDriverSettingsTests {
    @Test func enabledByDefault() throws {
        let suite = "ROSiliconTests.keyboard.\(UUID().uuidString)"
        let defaults = try #require(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        #expect(GameMacDriverSettings().commandShortcuts)
        #expect(GameMacDriverSettings.load(from: defaults).commandShortcuts)
        #expect(defaults.object(forKey: GameMacDriverSettings.shortcutsKey) == nil)
    }

    @Test(arguments: [true, false])
    func savedChoiceSurvivesReload(enabled: Bool) throws {
        let suite = "ROSiliconTests.keyboard.\(UUID().uuidString)"
        let defaults = try #require(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        GameMacDriverSettings(commandShortcuts: enabled).save(to: defaults)
        let reopened = try #require(UserDefaults(suiteName: suite))
        #expect(GameMacDriverSettings.load(from: reopened).commandShortcuts == enabled)
        #expect(reopened.object(forKey: GameMacDriverSettings.shortcutsKey) as? Bool == enabled)
    }

    @Test(arguments: [true, false])
    func onlyChangesTheGameEditMenu(enabled: Bool) {
        let settings = GameMacDriverSettings(commandShortcuts: enabled)
        #expect(settings.registryArguments == [
            "reg", "add", #"HKCU\Software\Wine\AppDefaults\Ragexe.exe\Mac Driver"#,
            "/v", "EditMenu", "/t", "REG_SZ", "/d", enabled ? "disabled" : "key", "/f"
        ])
    }

    @Test(arguments: [true, false])
    func appliesUsingTheEffectiveGameEnvironment(enabled: Bool) async throws {
        let settings = GameMacDriverSettings(commandShortcuts: enabled)
        let wine = URL(filePath: "/test/ROSilicon.app/Contents/Resources/Wine/bin/wine")
        let environment = [
            "WINEPREFIX": "/test/An overridden prefix with spaces",
            "WINELOADER": wine.path,
            "WINESERVER": "/test/wineserver",
            "DYLD_LIBRARY_PATH": "/test/external",
            "X87_SIDECAR_PATH": "/test/x87sidecar",
            "WINEDLLOVERRIDES": "d3d9=n,b",
            "WINEDEBUG": "+seh"
        ]
        let calls = Calls()
        try await settings.apply(wine: wine, environment: environment, reporter: .silent,
                                 supportsNativeFullscreen: false) {
            executable, arguments, actualEnvironment in
            #expect(executable == wine)
            #expect(arguments == settings.registryArguments)
            var expected = environment
            expected["WINEDEBUG"] = "-all"
            #expect(actualEnvironment == expected)
            await calls.record()
        }
        #expect(await calls.count == 1)
        #expect(environment["WINEDEBUG"] == "+seh")
    }

    @Test func repeatedApplicationsAndSwitchingOffAreIdempotent() async throws {
        let values = Values()
        let run: GameMacDriverSettings.Run = { _, arguments, _ in
            let index = try #require(arguments.firstIndex(of: "/d"))
            await values.record(arguments[index + 1])
        }
        for enabled in [true, true, false, false, true] {
            try await GameMacDriverSettings(commandShortcuts: enabled).apply(
                wine: URL(filePath: "/test/wine"),
                environment: ["WINEPREFIX": "/test/prefix"],
                reporter: .silent, supportsNativeFullscreen: false, run: run)
        }
        #expect(await values.items == ["disabled", "disabled", "key", "key", "disabled"])
    }

    @Test func fullscreenDefaultsOnAndRespectsSavedChoices() async throws {
        let suite = "ROSiliconTests.fullscreen.\(UUID().uuidString)"
        let defaults = try #require(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        #expect(GameMacDriverSettings().nativeFullscreen)
        defaults.set(false, forKey: GameMacDriverSettings.shortcutsKey)

        for choice in [nil, false, true] as [Bool?] {
            if let choice {
                var settings = GameMacDriverSettings.load(from: defaults)
                settings.nativeFullscreen = choice
                settings.save(to: defaults)
            }
            let saved = GameMacDriverSettings.load(from: defaults)
            #expect(defaults.object(forKey: GameMacDriverSettings.fullscreenKey) as? Bool == choice)
            #expect(saved.nativeFullscreen == (choice ?? true))
            #expect(!saved.commandShortcuts)
            let calls = Values()
            try await saved.apply(wine: URL(filePath: "/test/wine"),
                                  environment: ["WINEPREFIX": "/a different prefix", "WINEDEBUG": "+seh"],
                                  reporter: .silent, supportsNativeFullscreen: true) { _, args, env in
                #expect(env == ["WINEPREFIX": "/a different prefix", "WINEDEBUG": "-all"])
                if args != saved.registryArguments {
                    #expect(args == [
                        "reg", "add", #"HKCU\Software\Wine\AppDefaults\Ragexe.exe\Mac Driver"#,
                        "/v", "ForceNativeFullscreen", "/t", "REG_SZ", "/d",
                        choice == false ? "N" : "Y", "/f"
                    ])
                }
                await calls.record(args[4])
            }
            #expect(await calls.items == ["EditMenu", "ForceNativeFullscreen"])
        }
    }

    @Test(arguments: [true, false])
    func olderRuntimeKeepsKeyboardSettingOnly(enabled: Bool) async throws {
        let settings = GameMacDriverSettings(nativeFullscreen: enabled)
        let calls = Calls()
        try await settings.apply(wine: URL(filePath: "/test/wine"), environment: [:],
                                 reporter: .silent, supportsNativeFullscreen: false) { _, args, _ in
            #expect(args == settings.registryArguments)
            await calls.record()
        }
        #expect(await calls.count == 1)
    }

    @Test func fullscreenFailureDoesNotClaimSuccess() async throws {
        let logs = Calls()
        let reporter = Reporter(log: { _ in await logs.record() }, step: { _ in }, progress: { _ in })
        await #expect(throws: ProcessFailure.self) {
            try await GameMacDriverSettings().apply(
                wine: URL(filePath: "/test/wine"), environment: [:],
                reporter: reporter, supportsNativeFullscreen: true
            ) { _, args, _ in
                if args.contains("ForceNativeFullscreen") {
                    throw ProcessFailure(command: "wine", status: 5, output: "Access denied")
                }
            }
        }
        #expect(await logs.count == 1) // Only EditMenu succeeded.
    }

    @Test func registryFailureIsPropagatedWithoutSuccessLog() async {
        let logs = Calls()
        let reporter = Reporter(log: { _ in await logs.record() }, step: { _ in }, progress: { _ in })
        do {
            try await GameMacDriverSettings().apply(
                wine: URL(filePath: "/test/wine"), environment: [:], reporter: reporter
            ) { _, _, _ in
                throw ProcessFailure(command: "wine", status: 5, output: "Access denied")
            }
            Issue.record("Registry failure should stop installation/game launch")
        } catch let failure as ProcessFailure {
            #expect(failure.status == 5)
            #expect(failure.output == "Access denied")
        } catch {
            Issue.record("Unexpected error: \(error)")
        }
        #expect(await logs.count == 0)
    }

    @Test func cancellationBeforeApplyDoesNotLaunchWine() async {
        let calls = Calls()
        let task = Task {
            withUnsafeCurrentTask { $0?.cancel() }
            try await GameMacDriverSettings().apply(
                wine: URL(filePath: "/test/wine"), environment: [:], reporter: .silent
            ) { _, _, _ in await calls.record() }
        }
        do {
            try await task.value
            Issue.record("A cancelled task should not apply settings")
        } catch is CancellationError {
            // Expected.
        } catch {
            Issue.record("Unexpected error: \(error)")
        }
        #expect(await calls.count == 0)
    }

    @Test func cancellationAfterWriteDoesNotReportSuccess() async {
        let logs = Calls()
        let reporter = Reporter(log: { _ in await logs.record() }, step: { _ in }, progress: { _ in })
        let task = Task {
            try await GameMacDriverSettings().apply(
                wine: URL(filePath: "/test/wine"), environment: [:], reporter: reporter
            ) { _, _, _ in
                withUnsafeCurrentTask { $0?.cancel() }
            }
        }
        do {
            try await task.value
            Issue.record("Cancellation after a registry write should still stop launch")
        } catch is CancellationError {
            // Expected, even though the preference may already be applied.
        } catch {
            Issue.record("Unexpected error: \(error)")
        }
        #expect(await logs.count == 0)
    }

    @Test(arguments: ["en", "pt-BR", "es"])
    func shortcutStringsAreLocalized(language: String) throws {
        let root = URL(filePath: #filePath)
            .deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        let url = root.appending(path: "Resources/Localizations/\(language).lproj/Localizable.strings")
        let strings = try #require(PropertyListSerialization.propertyList(
            from: Data(contentsOf: url), format: nil) as? [String: String])
        for key in ["menu.command_shortcuts", "help.command_shortcuts",
                    "log.command_shortcuts_on", "log.command_shortcuts_off"] {
            let value = try #require(strings[key])
            #expect(!value.isEmpty)
            #expect(value != key)
        }
    }
}

private actor Calls {
    private(set) var count = 0
    func record() { count += 1 }
}

private actor Values {
    private(set) var items: [String] = []
    func record(_ value: String) { items.append(value) }
}
