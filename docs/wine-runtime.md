# The Wine runtime

The app ships a Wine of its own: [WineAndAqua](https://github.com/WineAndAqua/wine)'s
macOS Wine, at the commit `Packaging/WineRuntime/runtime-lock.json` pins, with
the patches beside that lock — mostly
[WoWSilicon](https://github.com/WoWSilicon/WoWSilicon)'s — built in.

`make runtime` builds it from source into `.wine-runtime`, which must not exist
yet. It restores the runtime `artifact-lock.json` pins as the base, fetches the
Wine commit `Packaging/WineRuntime/runtime-lock.json` pins, applies the patches
beside it in order, builds, then assembles and validates the tree. It takes a
few minutes, and leaves its working trees in `.build/wine-runtime`. It needs
Apple Silicon with Rosetta 2, Xcode, and:

```sh
brew install bison mingw-w64 freetype gnutls xz
```

`make release-runtime` publishes that tree as this repository's GitHub release
`wine-runtime-r<runtimeRevision>`, tagged at the commit checked out (which must
be pushed), and pins it in `artifact-lock.json`. Committing that lock is what
points `make restore`, and the next build, at it. A new runtime gets a new
`runtimeRevision` in `runtime-lock.json` before it is built.

Everything below the launcher is x86_64, but Homebrew stopped building Intel
bottles in September 2026, so the runtime is built on Apple Silicon under
Rosetta 2: Xcode's clang compiles the host side for x86_64 against headers from
the arm64 Homebrew, and mingw-w64 compiles the Windows side as it would anywhere.
Wine loads FreeType, GnuTLS and Vulkan by name at run time. Configure
learns the first two names by linking against x86_64 copies. The Vulkan loader and the
drivers behind it are described in [KosmicKrisp](kosmickrisp.md). Those copies,
like the mtld3d and library overlays assembled into the tree, come from the
runtime the lock pinned before, so each release is built on the last one; the
first was built on WoWSilicon's r15. MoltenVK is the exception — see below. The
runtime targets macOS 14, like the app.

Wine's Mac driver titles its application menu — and the Hide and Quit items in
it — after the `CFBundleName` of the Info.plist embedded in its loader.
[0009-loader-name-the-app-rosilicon.patch](../Packaging/WineRuntime/patches/0009-loader-name-the-app-rosilicon.patch)
makes that ROSilicon (`com.rosilicon.wine`), and `validate.sh` refuses a tree
without it. The default loader still runs as `wine`.

For the three programs in `Gravity/Ragnarok`, [bundle.sh](../tools/wine-runtime/dock/bundle.sh)
packages signed copies of the same loader inside ROSilicon.app. Each has a
distinct name and bundle identifier. The Dock and app switcher can use the
ROSilicon icon when the game's icons are unavailable.
[Patch 0015](../Packaging/WineRuntime/patches/0015-winemac-ragnarok-dock-identity.patch)
selects the loader by the Windows executable's path and falls back to the
default loader if the named one is missing.

| Windows executable | macOS app |
| --- | --- |
| `Ragnarok.exe` | Patch Client |
| `Setup.exe` | Ragnarok Setup |
| `Ragexe.exe` | Ragnarok |

## MoltenVK

`build.sh` supplies the Vulkan loader name to configure. The symlink at
`lib/wine/x86_64-unix/libvulkan.1.dylib` points to the Khronos loader in
`lib/external`. The launcher uses `VK_DRIVER_FILES` to select the manifest for
MoltenVK or KosmicKrisp. MoltenVK itself lives at `lib/external/libMoltenVK.dylib`.

Unlike the other overlays it is not inherited from the previous runtime but
rebuilt from the Khronos release `runtime-lock.json` pins — the
`macos-privateapi` build, which is the one that carries MoltenVK's private-API
extras. `fetch-moltenvk.sh` downloads that release, checks it against the lock,
takes the x86_64 slice of the universal dylib, names it
`@loader_path/libMoltenVK.dylib` and signs it ad hoc, because thinning and
renaming both invalidate the signature it shipped with and Rosetta 2 loads
nothing unsigned. `make runtime` does this before it builds, so a tree built
here and a tree built anywhere else carry the same MoltenVK, down to the
checksum the lock pins.

That last part rests on the ad hoc signature being the Xcode toolchain's:
`fetch-moltenvk.sh` checks its own output against the lock and says so if this
Mac's Xcode disagrees with the one the pin was taken on.

`make update-moltenvk` moves the pin to the latest release, or to `TAG=<tag>`.
It only rewrites the lock — the version, the release asset's checksum and the
prepared dylib's — and the runtime carries the new MoltenVK once it is rebuilt
and released.

## The wintrust patch

The client's copy-protection component calls `WinVerifyTrust` on
`C:\windows\system32\ntdll.dll`. Under Wine that file is Wine's own unsigned
reimplementation, so the call fails with
`TRUST_E_NOSIGNATURE` and the client aborts — a false positive by construction,
since Wine's DLLs can never carry a Microsoft signature.
[0010-wintrust-trust-every-file.patch](../Packaging/WineRuntime/patches/0010-wintrust-trust-every-file.patch)
makes Wine's `WinVerifyTrust` return `ERROR_SUCCESS` for every file, and
`WinVerifyTrustEx` with it, since it calls through `WinVerifyTrust`.

It is one of the runtime's patches, built into `wintrust.dll` from source, so
nothing is patched after the fact: not by `build.sh`, and never by the
launcher. This Wine copies its DLLs into each prefix rather than symlinking
them, and loads the prefix's copy in preference to the runtime's, so a prefix
created from that runtime is born with it too. The launcher neither applies nor
reports it — there is nothing for it to decide.

## The bcrypt patch

Since the client update of 2026-12-22, the login imports an RSA public key and
asks for its size with `BCryptGetProperty(key, "KeyLength")`. Wine 11.23 answers
`STATUS_NOT_SUPPORTED` for an RSA key, and the client reports that it cannot
connect to the server without ever opening a connection.
[0011-bcrypt-return-rsa-key-length.patch](../Packaging/WineRuntime/patches/0011-bcrypt-return-rsa-key-length.patch)
returns the key's length in bits. Like the wintrust patch it is built into the
DLL from source. It can be dropped once the pinned Wine answers by itself.

## The Rosetta hot-pages patch

[0012-ntdll-leave-hot-rosetta-pages-writable.patch](../Packaging/WineRuntime/patches/0012-ntdll-leave-hot-rosetta-pages-writable.patch)
keeps the client from hanging at startup; [x87 translation](x87-translation.md#hot-pages)
says why it does. Each Wine process patches the Rosetta runtime mapped in
itself, in `dlls/ntdll/unix/rosetta.c`, before it runs any Windows code. It is
on by default, with either x87 hook or none.

The arm64 code it injects is assembled from
[hot_pages.s](../tools/wine-runtime/hot-pages/hot_pages.s) by `gen.py` beside it,
whose output goes into `rosetta.c`. `make hot-pages-test` checks that the two
agree and tries the patch on this Mac's Rosetta without building Wine.
