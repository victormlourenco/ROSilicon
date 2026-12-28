import Foundation
import Testing
@testable import ROSilicon

@Suite(.timeLimit(.minutes(1)))
struct D3D9BackendTests {

    /// ROMetal is what a run gets unless the menu says otherwise, and DXVK
    /// is what it gets where ROMetal was not built in.
    @Test func rometalIsTheDefaultAndDXVKTheFallback() {
        #expect(D3D9Backend.default == .rometal)
        #expect(D3D9Backend.fallback == .dxvk)
    }

    /// The raw values are a stored preference and the value `RO_D3D9_BACKEND`
    /// takes, so they are not free to be renamed with the cases.
    @Test func rawValuesAreWhatThePreferenceAndTheOverrideHold() {
        #expect(D3D9Backend.dxvk.rawValue == "dxvk")
        #expect(D3D9Backend.rometal.rawValue == "rometal")
        #expect(D3D9Backend(rawValue: "rometal") == .rometal)
        #expect(D3D9Backend(rawValue: "vulkan") == nil)
    }

    /// Asking for ROMetal in an app that was built without it gets DXVK,
    /// rather than a run that fails on a missing d3d9.dll. Which way this goes
    /// is the build's to decide, so the test asks the same question the code
    /// does.
    @Test(.enabled(if: D3D9Backend.override == nil, "RO_D3D9_BACKEND already named one"))
    func rometalIsOnlyEverTheAnswerWhereItWasBuiltIn() {
        #expect(D3D9Backend.rometal.asShipped
            == (D3D9Backend.isROMetalBundled ? .rometal : .fallback))
        #expect(D3D9Backend.default.asShipped
            == (D3D9Backend.isROMetalBundled ? .rometal : .dxvk))
        #expect(D3D9Backend.dxvk.asShipped == .dxvk)
    }

    /// Both halves have to be in the bundle for ROMetal to count as built in:
    /// the PE d3d9.dll the prefix links, and the unixlib it reaches Metal
    /// through. Outside a bundle neither is there, which is the case the
    /// suite itself runs in.
    @Test func bundledMeansBothHalves() {
        let fm = FileManager.default
        let both = fm.fileExists(atPath: Paths.rometalDLL.path)
            && fm.fileExists(atPath: Paths.rometalUnixlib.path)
        #expect(D3D9Backend.isROMetalBundled == both)
    }

    /// Where the staged pieces lie, which is the layout `build.sh` writes:
    /// the d3d9.dll beside the app's other DLLs, and the bridge inside the
    /// bundled Wine tree, whose lib/wine every Wine process searches — the
    /// client included, which no launcher environment variable reaches.
    @Test func theStagedPiecesAreWhereBuildShPutsThem() {
        #expect(Paths.rometalDLL.path.hasSuffix("/rometal/d3d9.dll"))
        #expect(Paths.rometalUnixlib.path.hasSuffix("/Wine/lib/wine/\(WineArchitecture.bundled.unixFolder)/rometal.so"))
        #expect(Paths.rometalUnixlib.path.hasPrefix(Paths.bundledWineRoot.path))
        #expect(Paths.rometalBridgeDLL.path.hasSuffix("/Wine/lib/wine/i386-windows/rometal.dll"))
    }

    /// Only DXVK goes through Vulkan, which is what makes the Vulkan driver
    /// picker meaningless under ROMetal — and the MoltenVK variable with it.
    @Test func onlyDXVKUsesVulkan() {
        #expect(D3D9Backend.dxvk.usesVulkan)
        #expect(!D3D9Backend.rometal.usesVulkan)
    }

    /// ROMetal's runs load no Vulkan driver: every way of naming one is
    /// removed and the loader is told to load none. DXVK's keep the driver
    /// the environment named.
    @Test func rometalRunsLoadNoVulkanDriver() {
        let named = [
            "VK_DRIVER_FILES": "/x/moltenvk_icd.json",
            "VK_ICD_FILENAMES": "/x/old.json",
            "VK_ADD_DRIVER_FILES": "/x/extra.json",
            "PATH": "/usr/bin",
        ]
        var rometal = named
        D3D9Backend.rometal.adjustVulkanEnvironment(&rometal)
        #expect(rometal["VK_DRIVER_FILES"] == nil)
        #expect(rometal["VK_ICD_FILENAMES"] == nil)
        #expect(rometal["VK_ADD_DRIVER_FILES"] == nil)
        #expect(rometal["VK_LOADER_DRIVERS_DISABLE"] == "*")
        #expect(rometal["PATH"] == "/usr/bin")

        var dxvk = named
        D3D9Backend.dxvk.adjustVulkanEnvironment(&dxvk)
        #expect(dxvk == named)
    }

    /// Both backends need the native-first d3d9 override, or Wine loads its
    /// own D3D9 and the choice decided nothing.
    @Test func everyBackendOverridesD3D9() {
        for backend in D3D9Backend.allCases {
            #expect(backend.dllOverrides.contains("d3d9=n,b"), "\(backend) does not load")
        }
    }

    /// ROMetal's DirectDraw is loaded only when there is one to load, and
    /// DXVK leaves the client's DirectX 7 renderer on Wine's.
    @Test func onlyROMetalOverridesDDraw() {
        #expect(!D3D9Backend.dxvk.dllOverrides.contains("ddraw"))
        #expect(D3D9Backend.rometal.dllOverrides.contains("ddraw=n,b") == D3D9Backend.isROMetalDDrawBundled)
    }

    /// `prepare()` links one of these, so each case has to name a file the
    /// build actually stages — the DXVK built for the run's driver, or
    /// ROMetal's.
    @Test func eachBackendNamesItsOwnD3D9() {
        for driver in VulkanDriver.allCases {
            #expect(Paths.d3d9DLL(for: .dxvk, vulkan: driver) == Paths.dxvkDLL(for: driver))
            #expect(Paths.d3d9DLL(for: .rometal, vulkan: driver) == Paths.rometalDLL)
        }
    }
}
