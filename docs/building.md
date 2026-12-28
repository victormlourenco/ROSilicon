# Building ROSilicon

Everything below is for working on the launcher itself. To *play* the game you
only need the disk image from the [releases page](https://github.com/victormlourenco/ROSilicon/releases)
— see the [README](../README.md).

```sh
make runtime        # -> .wine-runtime-arm64, built and signed with the
                    #    profile in profile/ (once)
make steam-stub     # -> .steam-stub, the cross-compiled Steam stub (once)
make rometal        # -> .rometal, the renderer
make                # -> ROSilicon.app in this folder
make app-no-wine    # -> the app without Wine: UI work only, cannot install
make dmg            # -> the app and ROSilicon-<VERSION>.dmg, signed ad hoc
make bundle         # -> everything checked, signed with a Developer ID and
                    #    notarized, then the .dmg to hand out
make all            # -> the runtime when there is none, then bundle
make clean          # -> removes all of it, the runtime included
```

The runtime is the slow one, and it takes a provisioning profile from Apple to
run; [The Wine runtime](wine-runtime.md) says how to get it. `make`, `make dmg`
and `make bundle` build the stub and ROMetal themselves when they are out of
date, and stop when the runtime is not the one this checkout locks.

It takes an Apple Silicon Mac with macOS 27, Xcode 27 with its Metal toolchain
(`xcodebuild -downloadComponent MetalToolchain`), and mingw-w64 for the
[Steam stub](steam-stub.md) and ROMetal. The launcher itself targets macOS 26,
but the app asks for the macOS 27 its Wine needs.

The script builds the package, assembles the bundle — the Wine runtime from
`.wine-runtime-arm64` included — draws the icon and signs it. Set `APP_OUT` to
build elsewhere, and `WINE_RUNTIME`, `ROMETAL` or `STEAM_STUB` to ship one from
another folder. The version is read from the `VERSION` file, and names both the
bundle and the disk image.

The runtime goes in *before* the signature, since `codesign` seals everything
under `Resources/`.

The disk image is the one to hand to someone else: it opens on a window holding
the app beside a shortcut to `/Applications` to drag it onto, and wears the app's
own icon. Laying that window out is the Finder's job, so the first build asks for
permission to control it; refusing costs only the icon positions, and the image
is built either way.

## Testing

```sh
swift test
swift build -c release
```

Automated tests use an injected registry runner and isolated preference domains;
they do not launch Wine, download the client, or modify a real Wine prefix. What
they cannot cover is checked by hand against a disposable install root (`RO_ROOT`)
— [Keyboard](keyboard.md#verifying-by-hand) says how, for the one feature where
a passing test proves the least.

