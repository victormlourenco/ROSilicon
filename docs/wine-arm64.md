# The arm64 Wine runtime

Wine 11.23 brought native arm64 macOS support. This runtime uses it: Wine, its
server and its Mac driver run as arm64, and only the client's own 32-bit code is
emulated, by [FEX](https://github.com/FEX-Emu/FEX) inside the Wine process.
Rosetta 2 is not involved, and neither are the [x87 hooks](x87-translation.md)
or the hot-pages patch, which exist to work around it.

It needs macOS 27, so it sits beside the [x86_64 runtime](wine-runtime.md), which
is still what a plain `make` and the release workflow build.

## What it needs from Apple

Wine reserves the low 4 GB of its address space for 32-bit code. macOS allows an
arm64 process that only with `com.apple.developer.cross-architecture-support`,
an entitlement Apple restricts: it counts only beside a provisioning profile
that grants it. An ad hoc signature cannot carry it, and macOS kills the loader
at launch without it. So, unlike the rest of this repository, this runtime
cannot be run by someone who only builds it.

With a paid Apple Developer membership, at
[developer.apple.com/account](https://developer.apple.com/account) under
Certificates, Identifiers & Profiles:

1. **Certificate**: create a *Developer ID Application* one and open it, so it
   lands in the keychain with its private key. Only the account holder can. An
   *Apple Development* certificate cannot sign for other people's Macs.
2. **Identifier**: register an App ID, explicit, `com.rosilicon.wine`, with the
   *Cross-architecture Compatibility Framework* capability. The identifier has
   to match `loaderBundleIdentifier` in
   [runtime-lock.json](../Packaging/WineRuntimeArm64/runtime-lock.json) and the
   patch that names the loader; if it is taken, change it in both.
3. **Profile**: create a *Developer ID* provisioning profile for that App ID and
   that certificate, and download it. Keep it out of the repository; `.gitignore`
   covers `*.provisionprofile`.

`sign.sh` checks each of these and says which one is wrong.

## Building

It needs macOS 27, Xcode 27 and:

```sh
brew install bison cmake ninja pkg-config freetype gnutls jq
```

```sh
make runtime-arm64 PROFILE=~/path/to/ROSilicon_Wine.provisionprofile
make app-arm64
```

The first builds, signs and checks `.wine-runtime-arm64`; the second an app with
it. Without `PROFILE` the tree is built but does not run, and
`make sign-runtime-arm64 PROFILE=…` signs it later. The steps are separate
scripts in `tools/wine-runtime-arm64`: `build-fex.sh`, `build-wine.sh`,
`assemble.sh`, `sign.sh` and `validate.sh`. The compiler for the Windows side is
[llvm-mingw](https://github.com/mstorsjo/llvm-mingw), downloaded and checked
against the lock, since Homebrew's mingw-w64 has no aarch64 target.

## Releasing it

`make bundle-arm64` builds the app and `ROSilicon-<VERSION>-macos27.dmg` to hand to
other people. It signs the app with the Developer ID in the keychain and the
hardened runtime, has Apple notarize it, packs the disk image, and notarizes that
too, stapling both tickets (`tools/notarize.sh`). It uploads both to Apple.

It needs credentials in the keychain first, stored once from Terminal with an
[app-specific password](https://account.apple.com):

```sh
xcrun notarytool store-credentials ROSilicon --apple-id <email> --team-id <team>
```

`NOTARY_PROFILE=<name>` uses credentials stored under another name, and
`NOTARY_PROFILE= make bundle-arm64` signs without notarizing.

The name of the disk image differs from the x86_64 one's so that a release can hold
both: the x86_64 app for macOS 14 and up, this one for macOS 27. The release
workflow builds only the x86_64 one, since its runner has neither macOS 27 nor the
certificate. Add this one to the release it cuts, from a checkout of its tag:

```sh
gh release upload <VERSION> ROSilicon-<VERSION>-macos27.dmg
```

## What is in it

- **Wine** 12.0-rc3 from WineAndAqua, for `aarch64`, `arm64ec` and `i386`. WineAndAqua
  rather than WineHQ for msync and for `macdrv_functions`, which ROMetal draws
  through. The client is 32-bit, but GameGuard ships an x86-64 monitor
  (`GameMon64.des`), and ARM64EC is what hosts x86-64 programs.
- **FEX**, from the fork [Mach9](https://github.com/athei/mach9) keeps for macOS,
  which Wine loads as `xtajit.dll` for i386 code and `xtajit64.dll` for x86-64.
- **MoltenVK**, loaded directly. There is no Vulkan loader and no KosmicKrisp, so
  the launcher hides that choice.
- **ROMetal**, whose `rometal.so` is built for both architectures. It is the only
  renderer: the arm64 app carries no DXVK, and `build.sh` stops without ROMetal.

### The patches

`Packaging/WineRuntimeArm64/patches`, applied in order:

- **0001–0023** make Wine run x86 code through FEX on macOS. They are Alexander
  Theißen's, from Mach9 (LGPL), as
  [wine-macos-arm64](https://github.com/iagodpassos/wine-macos-arm64) carries
  them for 12.0-rc3, moved onto WineAndAqua. In the move:
  - Both use bit `0x80` of the page protection byte, WineAndAqua for
    `VPROT_COPIED` and FEX for `VPROT_EXECMODE`. The byte has no bit to spare, so
    WineAndAqua's copy-on-write simulation, an opt-in hack, is left out on arm64.
  - WineAndAqua's page toggling after `NtWriteVirtualMemory`, there for Rosetta,
    is left to x86_64.
- **0024–0033** are the x86_64 runtime's own. The cursor patch is down to reusing
  a cursor already built: Wine now hides the cursor with a transparent image
  itself. The x87sidecar and hot-pages patches are gone.

## In the launcher

The launcher reads the architecture from the lock inside the runtime
(`WineArchitecture`). With the arm64 one it:

- skips the Rosetta check and the x87 hooks (x87sidecar and rosettax87_jit, which
  the app does not carry), and hides their menu;
- always runs ROMetal, whatever was chosen before or `RO_D3D9_BACKEND` says, and
  hides the renderer menu;
- installs into `~/Library/Application Support/ROSilicon-arm64`, since a prefix
  belongs to the Wine that booted it. The game is copied from the same profile in
  the x86_64 install when there is one, which on APFS takes no extra space;
- sets `FEX_X87REDUCEDPRECISION=1`, so FEX computes x87 in doubles rather than in
  software. `FEX_X87REDUCEDPRECISION=0` in the ⌥ menu's extra environment turns
  that off.

## Where it stands

On macOS 27.3 with an M4 Max, the client starts, gets past GameGuard and plays,
no slower than with the x86_64 runtime. What is known to be left:

- **macOS 27 only.** The x86_64 runtime goes back to macOS 14, so both ship.
- **`fldcw` is slow in FEX**, some twenty times slower than under Rosetta with
  x87sidecar in a loop of nothing else. Other x87 code is on a par or faster. It
  has not shown in the game; making it faster takes a patch to FEX.
