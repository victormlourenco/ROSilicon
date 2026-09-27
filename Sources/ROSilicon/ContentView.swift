import SwiftUI

enum LogPanelLayout {
    /// The hard floor while the log is shut. It came down by the 18 points the
    /// header returned when it stopped reserving the title bar's empty band.
    static let collapsedMinimumHeight: CGFloat = 432

    /// The log well's 180 points plus its five points of bottom padding.
    static let addedHeight: CGFloat = 185

    static func minimumHeight(showingLog: Bool) -> CGFloat {
        collapsedMinimumHeight + (showingLog ? addedHeight : 0)
    }

    /// Preserve any height the person gave the window, adding or removing only
    /// the room occupied by the log. The minimum is a fallback for the first
    /// click, before SwiftUI has reported the window's actual content height.
    static func targetHeight(currentHeight: CGFloat, showingLog: Bool) -> CGFloat {
        let delta = showingLog ? addedHeight : -addedHeight
        return max(currentHeight + delta, minimumHeight(showingLog: showingLog))
    }
}

struct ContentView: View {
    @EnvironmentObject private var model: LauncherModel
    @StateObject private var modifiers = ModifierKeys()
    @State private var showLog = false
    @State private var confirmReinstall = false
    @State private var confirmQuit = false
    @State private var confirmClear = false
    @State private var confirmDeleteProfile = false
    @State private var editor: Editor?
    @State private var newProfileName = ""
    @State private var newProfileError: String?
    @State private var contentSize = CGSize(
        width: 640, height: LogPanelLayout.collapsedMinimumHeight)
    @State private var transitionSize: CGSize?

    /// The sheets: the text settings behind ⌥, each of the same shape, the
    /// name of a new profile, and ROMetal's settings.
    private enum Editor: String, Identifiable {
        case clientURL, wineDebug, environment, newProfile, rometal

        var id: String { rawValue }
    }

    var body: some View {
        // The panes float on the backdrop rather than being divided off from
        // one another by rules, so the dividers are gone and the spacing
        // between them does that work instead.
        VStack(spacing: 14) {
            header
            checklist
            Spacer(minLength: 0)
            controls
            logSection
        }
        .padding([.horizontal, .bottom], 16)
        // The title bar is hidden, but it still reserves a band of its own at
        // the top of the content. Nothing is named in the header any more, so
        // that band was empty space sitting above the two menus: the content
        // runs under it instead, and this padding is what holds them clear of
        // the window's own buttons, which end 24 points down and are off to the
        // left of them in any case.
        .padding(.top, 30)
        .ignoresSafeArea(.container, edges: .top)
        // In steady state this is only a floor, so the window remains freely
        // resizable. While the log is moving, min and max briefly meet at one
        // exact target. That lets SwiftUI resize its window in the same
        // transaction as the disclosure instead of racing a second AppKit
        // animation. The exact constraint is released when the animation ends.
        .frame(minWidth: transitionSize?.width ?? 640,
               idealWidth: transitionSize?.width,
               maxWidth: transitionSize?.width,
               minHeight: transitionSize?.height
                   ?? LogPanelLayout.minimumHeight(showingLog: showLog),
               idealHeight: transitionSize?.height,
               maxHeight: transitionSize?.height)
        .onGeometryChange(for: CGSize.self) { proxy in
            proxy.size
        } action: { size in
            contentSize = size
        }
        .logWindowResizeAnchor()
        // Last, so it paints the whole window and not just the panes: a
        // background takes no part in sizing, so it cannot disturb the minimum
        // just set.
        .background(GlassBackdrop())
        .confirmationDialog(
            Strings.reinstallTitle,
            isPresented: $confirmReinstall, titleVisibility: .visible
        ) {
            Button(Strings.reinstallConfirm, role: .destructive) {
                model.install(reinstallClient: true)
            }
            Button(Strings.cancel, role: .cancel) {}
        } message: {
            Text(Strings.reinstallMessage)
        }
        .confirmationDialog(
            Strings.quitTitle, isPresented: $confirmQuit, titleVisibility: .visible
        ) {
            Button(Strings.quitConfirm, role: .destructive) { model.quitGame() }
            Button(Strings.quitKeepPlaying, role: .cancel) {}
        } message: {
            Text(Strings.quitMessage)
        }
        .confirmationDialog(
            Strings.clearTitle, isPresented: $confirmClear, titleVisibility: .visible
        ) {
            Button(Strings.clearConfirm, role: .destructive) { model.clearInstallation() }
            Button(Strings.cancel, role: .cancel) {}
        } message: {
            Text(clearMessage)
        }
        .confirmationDialog(
            Strings.deleteProfileTitle(model.profile.displayName),
            isPresented: $confirmDeleteProfile, titleVisibility: .visible
        ) {
            Button(Strings.deleteProfileConfirm, role: .destructive) { model.deleteProfile() }
            Button(Strings.cancel, role: .cancel) {}
        } message: {
            Text(deleteProfileMessage)
        }
        .sheet(item: $editor) { sheet(for: $0) }
        .onAppear {
            model.refresh()
            modifiers.watch()
        }
    }

    // MARK: - Header

    /// The title bar is hidden, so the backdrop runs the whole height of the
    /// window and the window's own buttons sit straight on it. They keep their
    /// own band above this row, which is free to line up with the panes below
    /// it rather than starting clear of them. Nothing is named here — the row
    /// is the two menus, floating beside each other in one glass container so
    /// they behave as a pair, held to the right by the space to their left.
    private var header: some View {
        HStack(alignment: .center, spacing: 12) {
            Spacer()
            GlassGroup(spacing: 10) {
                HStack(spacing: 10) {
                    profileMenu
                    actionsMenu
                }
            }
        }
    }

    /// The profile the whole window is about, and where profiles are made and
    /// deleted. Locked while an install or a game is under way, each bound to
    /// the profile it started in.
    private var profileMenu: some View {
        Menu {
            Picker(Strings.menuProfile, selection: Binding(
                get: { model.profile }, set: { model.selectProfile($0) })
            ) {
                ForEach(model.profiles) { Text($0.displayName).tag($0) }
            }
            .pickerStyle(.inline)
            .labelsHidden()
            Divider()
            Button(Strings.menuNewProfile) {
                newProfileName = ""
                newProfileError = nil
                editor = .newProfile
            }
            Button(Strings.menuDeleteProfile(model.profile.displayName), role: .destructive) {
                confirmDeleteProfile = true
            }
            .disabled(!model.profile.isDeletable)
        } label: {
            Label(model.profile.displayName, systemImage: "person.crop.circle")
                .labelStyle(.titleAndIcon)
        }
        .glassMenuButton()
        .controlSize(.large)
        // The menu is mostly a picker, which AppKit renders as a pop-up button
        // — and that draws its chevron on a filled accent badge, far too loud
        // for a header of quiet glass. Hiding the indicator leaves the button
        // itself, which the icon and the hover already announce.
        .menuIndicator(.hidden)
        .fixedSize()
        .disabled(model.phase.isBusy)
        .help(Strings.profileHelp)
    }

    private var actionsMenu: some View {
        Menu {
            Button(Strings.menuShowGameFolder) { model.revealGameFolder() }
                .disabled(!model.status.clientReady)
            if modifiers.optionHeld {
                Button(Strings.menuShowInstallFolder) { model.revealInstallFolder() }
            }
            Divider()
            Toggle(Strings.menuCommandShortcuts, isOn: $model.commandShortcuts)
                .disabled(model.phase.isBusy)
                .help(Strings.commandShortcutsHelp)
            Toggle(Strings.menuFunctionKeys, isOn: $model.functionKeys)
                .help(Strings.functionKeysHelp)
            Toggle(Strings.menuDiscordPresence, isOn: $model.discordPresence)
                .help(Strings.discordPresenceHelp)
            Divider()
            Toggle(
                Strings.resolutionAdvertiseUsableScreen,
                isOn: $model.advertiseUsableScreenResolution)
                .disabled(model.phase.isBusy)
                .help(Strings.resolutionHelp)
            Button(Strings.resolutionOpenSetup) { model.openGameSetup() }
                .disabled(!model.canOpenGameSetup)
            Divider()
            Button(Strings.menuReinstallClient) { confirmReinstall = true }
                .disabled(model.phase.isBusy)
            if modifiers.optionHeld {
                Button(Strings.menuClientURL) { editor = .clientURL }
                Divider()
                Toggle(Strings.menuMetalHUD, isOn: $model.metalHUD)
                // Shown only in an app that was actually built with ROMetal,
                // and never over RO_D3D9_BACKEND: an empty choice is worse
                // than no choice.
                if D3D9Backend.isROMetalBundled, D3D9Backend.override == nil {
                    Picker(Strings.menuD3D9Backend, selection: $model.d3d9Backend) {
                        ForEach(D3D9Backend.allCases) { Text($0.menuLabel).tag($0) }
                    }
                    .pickerStyle(.menu)
                    .help(Strings.d3d9BackendHelp)
                }
                // ROMetal's settings are a sheet of their own rather than more
                // pickers in this menu. Shown in any app built with ROMetal, so
                // it stays where it is found, but only usable while ROMetal is
                // what will run: DXVK has no such choices.
                if D3D9Backend.isROMetalBundled {
                    Button(Strings.menuROMetalSettings) { editor = .rometal }
                        .disabled(model.d3d9Backend.asShipped != .rometal)
                }
                // Hidden where it cannot decide anything, for the same reason
                // the hook's picker is: before macOS 26 only MoltenVK runs,
                // and RO_VULKAN_DRIVER, when it names one, is ahead of the
                // menu. ROMetal rules it out too — it loads no Vulkan driver
                // at all, so the choice would sit there deciding nothing.
                if VulkanDriver.isKosmicKrispSupportedHere, VulkanDriver.override == nil,
                   model.d3d9Backend.asShipped.usesVulkan {
                    Picker(Strings.menuVulkanDriver, selection: $model.vulkanDriver) {
                        ForEach(VulkanDriver.allCases) { Text($0.menuLabel).tag($0) }
                    }
                    .pickerStyle(.menu)
                    .help(Strings.vulkanDriverHelp)
                }
                // Hidden rather than disabled before macOS 26: there is one
                // outcome there, and offering three would only suggest the
                // choice still does something.
                if X87Backend.isSupportedHere {
                    Picker(Strings.menuX87Backend, selection: $model.x87Backend) {
                        ForEach(X87Backend.allCases) { Text($0.menuLabel).tag($0) }
                    }
                    .pickerStyle(.menu)
                }
                Button(Strings.menuWineDebug) { editor = .wineDebug }
                Button(Strings.menuEnvironment) { editor = .environment }
                Divider()
                Button(Strings.menuWinecfg) { model.openWineTool(.winecfg) }
                    .disabled(!model.canOpenWineTools)
                Button(Strings.menuCommandPrompt) { model.openWineTool(.commandPrompt) }
                    .disabled(!model.canOpenWineTools)
                Divider()
                Button(Strings.menuCopyLog) { model.copyLog() }
                    .disabled(model.log.isEmpty)
            }
            Divider()
            Button(Strings.menuClearInstall, role: .destructive) { confirmClear = true }
                .disabled(model.phase.isBusy || !model.hasSomethingInstalled)
        } label: {
            Image(systemName: "ellipsis.circle")
                .font(.system(size: 16))
        }
        .glassMenuButton()
        .controlSize(.large)
        .menuIndicator(.hidden)
        .fixedSize()
        .help(Strings.menuMore)
    }

    // MARK: - Checklist

    private var checklist: some View {
        VStack(spacing: 0) {
            ForEach(Array(model.status.items.enumerated()), id: \.element.id) { index, item in
                if index > 0 { Divider().padding(.leading, 44) }
                HStack(spacing: 12) {
                    Image(systemName: symbol(item.state))
                        .font(.system(size: 15))
                        .foregroundStyle(color(item.state))
                        .frame(width: 20)
                    Text(item.title)
                    Spacer()
                    Text(item.detail)
                        .foregroundStyle(.secondary)
                        .font(.callout)
                        .lineLimit(1)
                        .truncationMode(.middle)
                }
                .padding(.horizontal, 16)
                .padding(.vertical, 11)
            }
        }
        .padding(.vertical, 5)
        .glassCard()
    }

    private func symbol(_ state: Status.State) -> String {
        switch state {
        case .ok: "checkmark.circle.fill"
        case .warning: "exclamationmark.triangle.fill"
        case .missing: "circle.dashed"
        }
    }

    private func color(_ state: Status.State) -> Color {
        switch state {
        case .ok: .green
        case .warning: .orange
        case .missing: .secondary
        }
    }

    // MARK: - Controls

    private var controls: some View {
        VStack(spacing: 14) {
            HStack(spacing: 8) {
                if model.phase.isBusy {
                    ProgressView().controlSize(.small)
                }
                Text(model.statusLine)
                    .font(.callout)
                    .foregroundStyle(model.failure == nil ? .primary : Color.red)
                    .lineLimit(2)
                    .multilineTextAlignment(.center)
                    .fixedSize(horizontal: false, vertical: true)
            }
            .frame(maxWidth: .infinity)

            if let progress = model.progress {
                VStack(spacing: 4) {
                    if let fraction = progress.fraction {
                        ProgressView(value: fraction)
                    } else {
                        ProgressView().progressViewStyle(.linear)
                    }
                    HStack {
                        Text(transferred(progress))
                        Spacer()
                        if progress.bytesPerSecond > 0 {
                            Text(rate(progress.bytesPerSecond))
                        }
                    }
                    .font(.caption.monospacedDigit())
                    .foregroundStyle(.secondary)
                }
            }

            HStack(spacing: 12) {
                switch model.phase {
                case .working:
                    Button(Strings.cancel) { model.cancel() }
                        .glassButton()
                        .controlSize(.large)
                case .running:
                    Button(Strings.quitGame) { confirmQuit = true }
                        .glassButton()
                        .controlSize(.large)
                case .idle:
                    Button(model.needsInstall ? Strings.install : Strings.repair) {
                        model.install()
                    }
                    .glassButton()
                    .controlSize(.large)
                }
                Spacer()
                Button {
                    model.play()
                } label: {
                    playLabel
                        .frame(minWidth: 90)
                }
                .glassActionButton()
                .keyboardShortcut(.defaultAction)
                .disabled(!model.canPlay)
                .animation(.easeInOut(duration: 0.15), value: model.isStarting)
            }
        }
        .padding(16)
        .glassCard()
    }

    /// A spinner in place of the triangle while a press is being held back,
    /// so the click visibly landed and there is no reason to click again.
    @ViewBuilder
    private var playLabel: some View {
        if model.isStarting {
            HStack(spacing: 6) {
                ProgressView().controlSize(.small)
                Text(Strings.starting)
            }
        } else {
            Label(Strings.play, systemImage: "play.fill")
        }
    }

    private func transferred(_ progress: DownloadProgress) -> String {
        let done = ByteCountFormatter.string(
            fromByteCount: progress.completed, countStyle: .file)
        guard let total = progress.total else { return done }
        return Strings.transferred(
            done, ByteCountFormatter.string(fromByteCount: total, countStyle: .file))
    }

    private func rate(_ bytesPerSecond: Double) -> String {
        Strings.perSecond(
            ByteCountFormatter.string(fromByteCount: Int64(bytesPerSecond), countStyle: .file))
    }

    // MARK: - Log

    private var logSection: some View {
        VStack(spacing: 0) {
            Button {
                toggleLog()
            } label: {
                HStack(spacing: 6) {
                    Image(systemName: "chevron.right")
                        .font(.caption.weight(.semibold))
                        .rotationEffect(.degrees(showLog ? 90 : 0))
                    Text(Strings.log)
                        .font(.callout)
                    if !showLog, let last = model.log.last {
                        Text(last.text)
                            .font(.caption)
                            .foregroundStyle(.secondary)
                            .lineLimit(1)
                            .truncationMode(.head)
                    }
                    Spacer()
                }
                .contentShape(Rectangle())
                .padding(.horizontal, 16)
                .padding(.vertical, 10)
            }
            .buttonStyle(.plain)
            .disabled(transitionSize != nil)

            if showLog {
                ScrollViewReader { proxy in
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 1) {
                            ForEach(model.log) { line in
                                Text(line.text)
                                    .font(.system(size: 11, design: .monospaced))
                                    .foregroundStyle(colour(line.kind))
                                    .textSelection(.enabled)
                                    .frame(maxWidth: .infinity, alignment: .leading)
                                    .id(line.id)
                            }
                        }
                        .padding(.horizontal, 14)
                        .padding(.vertical, 10)
                    }
                    .frame(height: 180)
                    .background(Color.primary.opacity(0.05))
                    .clipShape(RoundedRectangle(cornerRadius: 11, style: .continuous))
                    .padding(.horizontal, 5)
                    .padding(.bottom, 5)
                    .onChange(of: model.log.count) {
                        if let last = model.log.last { proxy.scrollTo(last.id, anchor: .bottom) }
                    }
                }
            }
        }
        .glassCard()
    }

    private func toggleLog() {
        guard transitionSize == nil else { return }
        let open = !showLog
        let target = CGSize(
            width: max(contentSize.width, 640),
            height: LogPanelLayout.targetHeight(
                currentHeight: contentSize.height, showingLog: open))

        withAnimation(
            .easeInOut(duration: 0.15), completionCriteria: .removed
        ) {
            transitionSize = target
            showLog = open
        } completion: {
            transitionSize = nil
        }
    }

    private func colour(_ kind: LauncherModel.LogLine.Kind) -> Color {
        switch kind {
        case .plain: .secondary
        case .step: .accentColor
        case .failure: .red
        }
    }

    private var clearMessage: String {
        let folder = model.installFolder.path(percentEncoded: false)
        guard let size = model.installedSizeText else {
            return Strings.clearMessageNoSize(folder)
        }
        return Strings.clearMessage(folder, size)
    }

    private var deleteProfileMessage: String {
        let folder = model.profileFolder.path(percentEncoded: false)
        guard let size = model.profileSizeText else {
            return Strings.deleteProfileMessageNoSize(folder)
        }
        return Strings.deleteProfileMessage(folder, size)
    }

    // MARK: - Sheets

    @ViewBuilder
    private func sheet(for editor: Editor) -> some View {
        switch editor {
        case .clientURL:
            editorSheet(
                title: Strings.clientURLTitle, explanation: Strings.clientURLExplanation,
                field: Strings.clientURLField, text: $model.clientURLText,
                default: Paths.defaultClientURL.absoluteString)
        case .wineDebug:
            editorSheet(
                title: Strings.wineDebugTitle, explanation: Strings.wineDebugExplanation,
                field: Strings.wineDebugField, text: $model.wineDebugText,
                default: LaunchOptions.defaultWineDebug)
        case .environment:
            editorSheet(
                title: Strings.environmentTitle, explanation: Strings.environmentExplanation,
                field: Strings.environmentField, text: $model.extraEnvironmentText,
                default: "")
        case .newProfile:
            newProfileSheet
        case .rometal:
            rometalSheet
        }
    }

    /// ROMetal's settings, together in one box: each a picker with what it
    /// does under it. Like the menu's choices they are saved as they change
    /// and take effect on the next launch, so there is nothing to confirm.
    private var rometalSheet: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(Strings.rometalSettingsTitle)
                .font(.headline)
            Text(Strings.rometalSettingsExplanation)
                .font(.callout)
                .foregroundStyle(.secondary)
            GroupBox {
                VStack(alignment: .leading, spacing: 14) {
                    rometalSetting(Strings.menuRenderScaleTitle, help: Strings.renderScaleHelp,
                                   selection: $model.rometalRenderScale,
                                   options: ROMetalRenderScale.allCases) { $0.menuLabel }
                    Divider()
                    rometalSetting(Strings.menuAATitle, help: Strings.aaHelp,
                                   selection: $model.rometalAntiAliasing,
                                   options: ROMetalAntiAliasing.allCases) { $0.menuLabel }
                    Divider()
                    // Sprites drawn finer need the pixels to show them in.
                    rometalSetting(Strings.menuSpritesTitle, help: Strings.spritesHelp,
                                   selection: $model.rometalSprites,
                                   options: ROMetalSpriteUpscaler.allCases,
                                   disabled: model.rometalRenderScale == .x1) { $0.menuLabel }
                    Divider()
                    rometalSetting(Strings.menuFrameCapTitle, help: Strings.frameCapHelp,
                                   selection: $model.rometalFrameCap,
                                   options: ROMetalFrameCap.allCases) { $0.menuLabel }
                }
                .padding(8)
            }
            HStack {
                Button(Strings.rometalRestoreDefaults) {
                    model.rometalRenderScale = .default
                    model.rometalAntiAliasing = .default
                    model.rometalSprites = .default
                    model.rometalFrameCap = .default
                }
                .disabled(model.rometalRenderScale == .default && model.rometalAntiAliasing == .default
                          && model.rometalSprites == .default && model.rometalFrameCap == .default)
                Spacer()
                Button(Strings.done) { editor = nil }
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 460)
    }

    private func rometalSetting<Option: Hashable & Identifiable>(
        _ title: String, help: String, selection: Binding<Option>, options: [Option],
        disabled: Bool = false, label: @escaping (Option) -> String
    ) -> some View {
        VStack(alignment: .leading, spacing: 4) {
            Picker(title, selection: selection) {
                ForEach(options) { Text(label($0)).tag($0) }
            }
            .pickerStyle(.menu)
            .disabled(disabled)
            Text(help)
                .font(.caption)
                .foregroundStyle(.secondary)
                .fixedSize(horizontal: false, vertical: true)
        }
    }

    /// One shape for all three: a line of explanation, the field itself, and a
    /// way back to the default for anyone who has typed themselves into a
    /// corner. Nothing needs confirming — the model writes every keystroke
    /// through to defaults, and none of these take effect before the next
    /// launch.
    private func editorSheet(
        title: String, explanation: String, field: String,
        text: Binding<String>, default defaultValue: String
    ) -> some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(title)
                .font(.headline)
            Text(explanation)
                .font(.callout)
                .foregroundStyle(.secondary)
            TextField(field, text: text, axis: .vertical)
                .textFieldStyle(.roundedBorder)
                .lineLimit(2...4)
                .font(.system(size: 11, design: .monospaced))
            HStack {
                Button(Strings.resetToDefault) { text.wrappedValue = defaultValue }
                    .disabled(text.wrappedValue == defaultValue)
                Spacer()
                Button(Strings.done) { editor = nil }
                    .keyboardShortcut(.defaultAction)
            }
        }
        .padding(20)
        .frame(width: 460)
    }

    /// The new profile's name, checked as it is typed so Create is only ever
    /// pressed on one that will do. An empty field is not a mistake yet, so it
    /// only keeps Create disabled.
    private var newProfileSheet: some View {
        let problem = model.profileNameProblem(newProfileName)
        let typed = !newProfileName.trimmingCharacters(in: .whitespaces).isEmpty
        return VStack(alignment: .leading, spacing: 12) {
            Text(Strings.newProfileTitle)
                .font(.headline)
            Text(Strings.newProfileExplanation)
                .font(.callout)
                .foregroundStyle(.secondary)
            TextField(Strings.newProfileField, text: $newProfileName)
                .textFieldStyle(.roundedBorder)
            if let message = newProfileError ?? (typed ? problem : nil) {
                Text(message)
                    .font(.callout)
                    .foregroundStyle(.red)
            }
            HStack {
                Spacer()
                Button(Strings.cancel) { editor = nil }
                    .keyboardShortcut(.cancelAction)
                Button(Strings.newProfileCreate) { createProfile() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(problem != nil)
            }
        }
        .padding(20)
        .frame(width: 460)
        .onChange(of: newProfileName) { newProfileError = nil }
    }

    /// A name that passed the check can still fail on disk; that says so in
    /// the sheet rather than closing it.
    private func createProfile() {
        do {
            try model.createProfile(named: newProfileName)
            editor = nil
        } catch {
            newProfileError = error.localizedDescription
        }
    }
}

private extension View {
    @ViewBuilder
    func logWindowResizeAnchor() -> some View {
        if #available(macOS 26.0, *) {
            windowResizeAnchor(.topLeading)
        } else {
            self
        }
    }
}
