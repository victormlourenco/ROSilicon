import Foundation
import Testing
@testable import ROSilicon

/// The links `prepare()` puts in the prefix. Every Play goes through them,
/// the second client's included, while the first may be loading from them.
@Suite(.timeLimit(.minutes(1)))
struct PrefixLinkTests {

    /// Rewriting a link that is already right would leave a moment with no
    /// d3d9.dll at all, and a client starting in that moment would fall back
    /// to Wine's own Direct3D.
    @Test func aLinkAlreadyPointingAtItsTargetIsLeftAlone() throws {
        let scratch = try TemporaryDirectory()
        let target = try scratch.write(Data("dxvk".utf8), to: "app/d3d9.dll")
        let location = try scratch.makeDirectory("game").appending(path: "d3d9.dll")

        try GameRunner.link(target, at: location)
        let first = try fileNumber(of: location)
        try GameRunner.link(target, at: location)

        #expect(try fileNumber(of: location) == first)
        #expect(try destination(of: location) == target.path)
    }

    /// The app moved since the last launch: the old link dangles and is
    /// replaced rather than followed.
    @Test func aLinkToAnAppThatMovedIsReplaced() throws {
        let scratch = try TemporaryDirectory()
        let moved = scratch.url.appending(path: "old/d3d9.dll")
        let target = try scratch.write(Data("dxvk".utf8), to: "app/d3d9.dll")
        let location = try scratch.makeDirectory("game").appending(path: "d3d9.dll")
        try FileManager.default.createSymbolicLink(at: location, withDestinationURL: moved)

        try GameRunner.link(target, at: location)

        #expect(try destination(of: location) == target.path)
    }

    @Test func aFileWhereTheLinkBelongsIsReplaced() throws {
        let scratch = try TemporaryDirectory()
        let target = try scratch.write(Data("dxvk".utf8), to: "app/d3d9.dll")
        let location = try scratch.write(Data("stale copy".utf8), to: "game/d3d9.dll")

        try GameRunner.link(target, at: location)

        #expect(try destination(of: location) == target.path)
    }

    /// The link an older version left beside Ragexe.exe goes, or the client
    /// would keep loading DXVK through it and a moved app would dangle there.
    @Test func theLinkOlderVersionsLeftInTheGameFolderIsCleared() throws {
        let scratch = try TemporaryDirectory()
        let target = try scratch.write(Data("dxvk".utf8), to: "app/d3d9.dll")
        let stale = try scratch.makeDirectory("game").appending(path: "d3d9.dll")
        try FileManager.default.createSymbolicLink(at: stale, withDestinationURL: target)

        GameRunner.removeStaleLink(at: stale)

        #expect(!FileManager.default.fileExists(atPath: stale.path))
    }

    /// A real d3d9.dll in the game folder was put there by hand — a different
    /// DXVK, say. Deleting someone's file is not what clearing a link means.
    @Test func aRealDLLInTheGameFolderIsLeftAlone() throws {
        let scratch = try TemporaryDirectory()
        let theirs = try scratch.write(Data("theirs".utf8), to: "game/d3d9.dll")

        GameRunner.removeStaleLink(at: theirs)

        #expect(try Data(contentsOf: theirs) == Data("theirs".utf8))
    }

    /// Nothing there is the normal case from the second launch on.
    @Test func clearingALinkThatIsNotThereDoesNothing() throws {
        let scratch = try TemporaryDirectory()
        GameRunner.removeStaleLink(at: scratch.url.appending(path: "game/d3d9.dll"))
    }

    /// A run that is not ROMetal's finds ROMetal's ddraw.dll linked into the
    /// prefix — from an app that has since moved, even — and links Wine's
    /// own back in its place.
    @Test func ourDDrawIsReplacedByWinesOwn() throws {
        let scratch = try TemporaryDirectory()
        let builtin = try scratch.write(Data("wine".utf8), to: "wine/lib/wine/i386-windows/ddraw.dll")
        let ours = scratch.url.appending(path: "app/rometal/ddraw.dll")
        let location = try scratch.makeDirectory("syswow64").appending(path: "ddraw.dll")
        let movedApp = scratch.url.appending(path: "old-app/rometal/ddraw.dll")
        try FileManager.default.createSymbolicLink(at: location, withDestinationURL: movedApp)

        try GameRunner.restoreWineDLL(builtin, replacing: ours, at: location)

        #expect(try destination(of: location) == builtin.path)
    }

    /// wineboot's placeholder is Wine's own already, and a link that is not
    /// ROMetal's is not the launcher's to touch.
    @Test func anythingButOurDDrawIsLeftAlone() throws {
        let scratch = try TemporaryDirectory()
        let builtin = try scratch.write(Data("wine".utf8), to: "wine/ddraw.dll")
        let ours = scratch.url.appending(path: "app/rometal/ddraw.dll")
        let placeholder = try scratch.write(Data("placeholder".utf8), to: "syswow64/ddraw.dll")
        let theirsTarget = try scratch.write(Data("theirs".utf8), to: "elsewhere/ddraw.dll")
        let theirs = scratch.url.appending(path: "syswow64/other.dll")
        try FileManager.default.createSymbolicLink(at: theirs, withDestinationURL: theirsTarget)

        try GameRunner.restoreWineDLL(builtin, replacing: ours, at: placeholder)
        try GameRunner.restoreWineDLL(builtin, replacing: ours, at: theirs)

        #expect(try Data(contentsOf: placeholder) == Data("placeholder".utf8))
        #expect(try destination(of: theirs) == theirsTarget.path)
    }

    private func destination(of link: URL) throws -> String {
        try FileManager.default.destinationOfSymbolicLink(atPath: link.path)
    }

    /// The link's own inode, not its target's.
    private func fileNumber(of link: URL) throws -> Int {
        try #require(
            FileManager.default.attributesOfItem(atPath: link.path)[.systemFileNumber] as? Int)
    }
}
