# The Wine runtime

The app ships a Wine of its own, native to Apple Silicon: Wine, its server and
its Mac driver run as arm64, and only the client's own code is emulated, by
[FEX](https://github.com/FEX-Emu/FEX) inside the Wine process. Rosetta 2 is not
involved. It needs macOS 27.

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
   that certificate, download it and put it in `profile/`, where `make` looks for
   it. It stays out of the repository: `.gitignore` covers `*.provisionprofile`.

`sign.sh` checks each of these and says which one is wrong.

## Building

It needs macOS 27, Xcode 27 and:

```sh
brew install bison cmake ninja pkg-config freetype gnutls jq
```

```sh
make runtime
make
```

The first builds, signs and checks `.wine-runtime-arm64`; the second an app with
it. Without a profile in `profile/` the tree is built but does not run, and
`make sign-runtime` signs it later. `PROFILE=<file>` names one kept elsewhere. The steps are separate
scripts in `tools/wine-runtime-arm64`: `build-fex.sh`, `build-wine.sh`,
`assemble.sh`, `sign.sh` and `validate.sh`. The compiler for the Windows side is
[llvm-mingw](https://github.com/mstorsjo/llvm-mingw), downloaded and checked
against the lock, since Homebrew's mingw-w64 has no aarch64 target.

The app only takes a runtime whose lock is this checkout's. When the lock
changes, move `.wine-runtime-arm64` aside and run `make runtime` again.

## Releasing

`make bundle` builds the app and `ROSilicon-<VERSION>.dmg` to hand to other
people. It signs the app with the Developer ID in the keychain and the hardened
runtime, has Apple notarize it, packs the disk image, and notarizes that too,
stapling both tickets (`tools/notarize.sh`). It uploads both to Apple.

It needs credentials in the keychain first, stored once from Terminal with an
[app-specific password](https://account.apple.com):

```sh
xcrun notarytool store-credentials ROSilicon --apple-id <email> --team-id <team>
```

`make bundle NOTARY_PROFILE=<name>` uses credentials stored under another name,
and `make bundle NOTARY_PROFILE=` signs without notarizing.

A release is cut from a Mac that has the certificate and the profile. Change
`VERSION`, commit it, and:

```sh
make bundle
git tag <VERSION> && git push origin HEAD <VERSION>
gh release create <VERSION> ROSilicon-<VERSION>.dmg --title <VERSION> --generate-notes
```

## What is in it

- **Wine** 12.0-rc3 from WineAndAqua, for `aarch64`, `arm64ec` and `i386`. WineAndAqua
  rather than WineHQ for msync and for `macdrv_functions`, which ROMetal draws
  through. The client is 32-bit, but GameGuard ships an x86-64 monitor
  (`GameMon64.des`), and ARM64EC is what hosts x86-64 programs.
- **FEX**, from the fork [Mach9](https://github.com/athei/mach9) keeps for macOS,
  which Wine loads as `xtajit.dll` for i386 code and `xtajit64.dll` for x86-64.
- **FreeType** and **GnuTLS**, with what they depend on, in `lib/external`.
- **ROMetal**'s bridge, which `build.sh` adds when it assembles the app. It is
  the only renderer and draws straight onto Metal, so Wine is built without
  Vulkan and the runtime carries no Vulkan driver.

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
- **0024–0032** are for this app and its client, most of them from
  [WoWSilicon](https://github.com/WoWSilicon/WoWSilicon).

[0032-loader-name-the-app-rosilicon.patch](../Packaging/WineRuntimeArm64/patches/0032-loader-name-the-app-rosilicon.patch)
is why the menu bar says ROSilicon while the game runs: Wine's Mac driver titles
its application menu after the `CFBundleName` of the loader's Info.plist.

### The wintrust patch

The client's copy-protection component calls `WinVerifyTrust` on
`C:\windows\system32\ntdll.dll`. Under Wine that file is Wine's own unsigned
reimplementation, so the call fails with `TRUST_E_NOSIGNATURE` and the client
aborts — a false positive by construction, since Wine's DLLs can never carry a
Microsoft signature.
[0028-wintrust-trust-every-file.patch](../Packaging/WineRuntimeArm64/patches/0028-wintrust-trust-every-file.patch)
makes Wine's `WinVerifyTrust` return `ERROR_SUCCESS` for every file, and
`WinVerifyTrustEx` with it, since it calls through `WinVerifyTrust`. This Wine
copies its DLLs into each prefix, so a prefix created from the runtime is born
with it.

### The bcrypt patch

Since the client update of 2026-12-22, the login imports an RSA public key and
asks for its size with `BCryptGetProperty(key, "KeyLength")`. Without
[0029-bcrypt-return-rsa-key-length.patch](../Packaging/WineRuntimeArm64/patches/0029-bcrypt-return-rsa-key-length.patch)
Wine answers `STATUS_NOT_SUPPORTED` for an RSA key, and the client reports that
it cannot connect to the server without ever opening a connection. The patch can
be dropped once the pinned Wine answers by itself.

## In the launcher

- It installs into `~/Library/Application Support/ROSilicon-arm64`. Versions with
  the x86_64 Wine used `ROSilicon`, and a prefix belongs to the Wine that booted
  it. The game is copied from the same profile there when there is one, which on
  APFS takes no extra space; the old folder is left as it was.
- It sets `FEX_X87REDUCEDPRECISION=1`, so FEX computes x87 in doubles rather than
  in software. `FEX_X87REDUCEDPRECISION=0` in the ⌥ menu's extra environment
  turns that off.

## Where it stands

On macOS 27.3 with an M4 Max, the client starts, gets past GameGuard and plays,
no slower than the x86_64 runtime did under Rosetta 2. That was seen with
revision 1, which still carried MoltenVK. What is known to be left:

- **`fldcw` is slow in FEX**, some twenty times slower than under Rosetta with
  its x87 hook in a loop of nothing else. Other x87 code is on a par or faster. It
  has not shown in the game; making it faster takes a patch to FEX.
