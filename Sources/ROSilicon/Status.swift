import Foundation

/// What is installed right now — the checklist the window shows.
struct Status: Sendable {
    enum State: Sendable { case ok, warning, missing }

    struct Item: Identifiable, Sendable {
        let id: String
        let title: String
        let detail: String
        let state: State
    }

    var items: [Item] = []
    /// Bytes on disk under the install folder, nil when there is nothing there.
    var installedSize: Int64?
    /// Bytes in the profile's own prefix, for the confirmation before deleting
    /// it. nil for the default profile, which cannot be deleted.
    var profileSize: Int64?
    var wineReady = false
    var prefixReady = false
    var clientReady = false

    var canPlay: Bool { wineReady && prefixReady && clientReady }

    /// Inspects the folder, as far as the profile in `paths` goes. Cheap
    /// enough to re-run whenever the window reappears.
    static func inspect(_ paths: Paths) -> Status {
        let fm = FileManager.default
        var status = Status()

        // 0. Rosetta 2, which every x86 instruction below the launcher needs.
        //    It gates installing, not playing: the check reads paths Apple owns
        //    and could move, and a wrong answer must not be able to lock
        //    someone out of a game that is already installed and working.
        //    The arm64 Wine has no use for it, so there is no line for it.
        if WineArchitecture.bundled.usesRosetta {
            let rosetta = Rosetta.state
            let rosettaDetail: String = switch rosetta {
            case .ready: Strings.rosettaInstalled
            case .missing: Strings.notInstalled
            case .notAppleSilicon: Strings.rosettaNeedsAppleSilicon
            }
            let rosettaState: State = switch rosetta {
            case .ready: .ok
            case .missing: .missing
            case .notAppleSilicon: .warning
            }
            status.items.append(Item(
                id: "rosetta", title: Strings.itemRosetta,
                detail: rosettaDetail, state: rosettaState))
        }

        // 1. The Wine runtime, which rides inside the app together with
        //    x87sidecar: there is nothing to install, only to check. It is
        //    missing only from a build assembled without one.
        let version = Paths.bundledWineVersion
        let wineUsable = fm.isExecutableFile(atPath: paths.wine.path)
        let hookReady = !WineArchitecture.bundled.usesRosetta || Paths.x87Sidecar != nil
        if let version, wineUsable, hookReady {
            status.wineReady = true
            status.items.append(Item(
                id: "wine", title: Strings.itemWine,
                detail: Strings.wineVersion(version), state: .ok))
        } else {
            status.items.append(Item(
                id: "wine", title: Strings.itemWine,
                detail: version == nil || !wineUsable
                    ? Strings.notInstalled : Strings.incompleteInstallAgain,
                state: .missing))
        }

        // 2. The Wine prefix, named by where it sits in the install folder so
        //    one profile's is told from another's at a glance.
        status.prefixReady = paths.prefixInitialized
        status.items.append(Item(
            id: "prefix", title: Strings.itemPrefix,
            detail: status.prefixReady
                ? paths.profile.folder + "/"
                : (fm.fileExists(atPath: paths.prefix.path)
                    ? Strings.incomplete : Strings.notCreated),
            state: status.prefixReady ? .ok : .missing))

        // 3. The game client
        status.clientReady = fm.fileExists(atPath: paths.ragexe.path)
        var clientDetail = Strings.notInstalled
        if status.clientReady {
            let modified = (try? paths.ragexe.resourceValues(forKeys: [.contentModificationDateKey]))?
                .contentModificationDate
            clientDetail = modified.map {
                Strings.clientDated($0.formatted(date: .abbreviated, time: .omitted))
            } ?? "Ragexe.exe"
        }
        status.items.append(Item(
            id: "client", title: Strings.itemClient, detail: clientDetail,
            state: status.clientReady ? .ok : .missing))

        status.installedSize = sizeOnDisk(paths.root)
        if paths.profile.isDeletable { status.profileSize = sizeOnDisk(paths.prefix) }
        return status
    }

    /// Walks a folder so the confirmations can say how much is about to go.
    private static func sizeOnDisk(_ url: URL) -> Int64? {
        let keys: [URLResourceKey] = [.totalFileAllocatedSizeKey, .fileAllocatedSizeKey]
        guard let walker = FileManager.default.enumerator(
            at: url, includingPropertiesForKeys: keys,
            options: [.skipsHiddenFiles], errorHandler: { _, _ in true })
        else { return nil }

        var total: Int64 = 0
        for case let file as URL in walker {
            let values = try? file.resourceValues(forKeys: Set(keys))
            total += Int64(values?.totalFileAllocatedSize ?? values?.fileAllocatedSize ?? 0)
        }
        return total
    }
}
