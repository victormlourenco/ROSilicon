# A thin wrapper over build.sh, which does the real work. The script cds to its
# own folder and swift build already tracks what needs recompiling, so nearly
# every target here is phony: make chooses nothing, it only names the builds.
# The Steam stub and DXVK are the exceptions — see the rules near the bottom.
#
# APP_OUT builds somewhere other than this folder, the same as it does for
# build.sh:  make APP_OUT=/tmp/ro dmg
#
# WINE_RUNTIME points at the Wine tree the app ships; build.sh copies it into
# ROSilicon.app/Contents/Resources/Wine, and the app installs from there.
#
# STEAM_STUB points at the folder holding the built steam_stub.exe, which
# build.sh copies into ROSilicon.app/Contents/Resources.
#
# The folders and locks still say D9VK, which is what this repository has always
# called its DXVK build; the target is `make dxvk`, and `make d9vk` still works.
#
# D9VK points at the folder holding the built d3d9.dll. It is the one build
# product with a checked-in fallback: building DXVK needs a Windows
# cross-compiler and several minutes, so an ordinary `make` uses
# Resources/d9vk/d3d9.dll unless a build is sitting in .d9vk. `make bundle`
# builds and checks its own either way.

APP_NAME := ROSilicon
OUT      := $(or $(APP_OUT),.)
WINE_RUNTIME ?= $(CURDIR)/.wine-runtime
STEAM_STUB   ?= $(CURDIR)/.steam-stub
D9VK         ?= $(CURDIR)/.d9vk
KOSMICKRISP  ?= $(CURDIR)/.kosmickrisp
WINE_RUNTIME_ARM64 ?= $(CURDIR)/.wine-runtime-arm64
ROMETAL      ?= $(CURDIR)/.rometal

STEAM_STUB_EXE := $(STEAM_STUB)/steam_stub.exe
STEAM_STUB_SRC := tools/steam-stub/steam_stub.c tools/steam-stub/build.sh

D9VK_DLL := $(D9VK)/d3d9.dll
D9VK_SRC := tools/d9vk/build.sh Packaging/D9VK/source-lock.json \
            $(wildcard Packaging/D9VK/patches/*.patch)
# The build KosmicKrisp gets: K0bin's master, with the patch that lets it run
# without the features KosmicKrisp lacks, and the rest for speed.
D9VK_KK_LOCK := Packaging/D9VK/kosmickrisp/source-lock.json
D9VK_KK_DLL  := $(D9VK)/kosmickrisp/d3d9.dll
D9VK_KK_SRC  := tools/d9vk/build.sh $(D9VK_KK_LOCK) \
                $(wildcard Packaging/D9VK/kosmickrisp/patches/*.patch)

KOSMICKRISP_DYLIB := $(KOSMICKRISP)/libvulkan_kosmickrisp.dylib
KOSMICKRISP_SRC   := tools/kosmickrisp/build.sh Packaging/KosmicKrisp/source-lock.json \
                     $(wildcard Packaging/KosmicKrisp/patches/*.patch)

# ROMetal, the renderer in Renderer/. Built from this repository in seconds by
# Renderer/Makefile, which rebuilds it when a source changes.

# build.sh reads these out of the environment; unset and empty both mean "here".
export APP_OUT WINE_RUNTIME STEAM_STUB D9VK ROMETAL

.DEFAULT_GOAL := app
.PHONY: all app app-no-wine dmg run test clean help validate_wine_runtime \
        validate_steam_stub update-mtld3d update-x87sidecar update-moltenvk restore runtime \
        release-runtime runtime-arm64 app-arm64 sign-runtime-arm64 validate-runtime-arm64 bundle-arm64 hot-pages-test bundle steam-stub steam-stub-toolchain \
        validate_d9vk dxvk dxvk-toolchain d9vk d9vk-toolchain \
        kosmickrisp kosmickrisp-toolchain rometal rometal-test rometal-bench validate_rometal

# Everything the app can ship, then the app and the disk image holding it.
#
# Written out as recursive make rather than prerequisites so the order holds
# under `make -j`: KosmicKrisp has to be built before the runtime, which takes
# its two dylibs from .kosmickrisp the first time, and the runtime has to exist
# before `bundle` validates it. The pieces are each cached or skipped when they
# are already there, so a second `make all` is only the app.
#
# The runtime is the one that cannot simply be re-run: build-runtime.sh refuses
# a WINE_RUNTIME that already exists, so it is a file target here and make
# leaves it alone once there is one. That also means `all` will not replace an
# older runtime restored from a release with the revision this checkout locks —
# `bundle` then stops, since the tree does not match the lock. Move .wine-runtime aside and
# `make runtime` for that.
all:
	$(MAKE) dxvk
	$(MAKE) rometal
	$(MAKE) kosmickrisp
	$(MAKE) $(WINE_RUNTIME)/bin/wine
	$(MAKE) bundle

# Note this is not what ./build.sh on its own does — that packs a .dmg too.
# Laying the disk image out drives the Finder and takes a while, so the bare
# .app is the default for the edit-build-run loop.
app: $(STEAM_STUB_EXE)
	./build.sh --no-dmg

# The same, minus the Wine runtime: seconds quicker and enough for work on the
# UI, but the app it builds cannot install.
app-no-wine: $(STEAM_STUB_EXE)
	./build.sh --no-dmg --no-wine

# The .app and the .dmg to hand to someone else, named after VERSION.
dmg: $(STEAM_STUB_EXE)
	./build.sh

run: app
	open "$(OUT)/$(APP_NAME).app"

# The suite is swift-testing, so it builds the package on its own and never
# needs the .app. FILTER narrows it down to the tests whose names match:
#     make FILTER=Downloader test
test:
	swift test $(if $(FILTER),--filter "$(FILTER)",)

# The build products, every one of them gitignored — the Wine runtime, the Steam
# stub and the built DXVK included, so `make runtime` can start over. Getting
# the runtime back takes `make restore` or `make runtime`, both slow, and so
# does `make d9vk`. Only this folder's copies go: a WINE_RUNTIME, STEAM_STUB or
# D9VK pointed elsewhere is left alone.
clean:
	rm -rf .build .wine-runtime .wine-runtime-arm64 .steam-stub .d9vk .kosmickrisp .rometal .rometal-build "$(OUT)/$(APP_NAME).app" "$(OUT)"/$(APP_NAME)-*.dmg

help:
	@echo "The main ones"
	@echo "  make all         build everything shippable, then the .app and the .dmg"
	@echo "  make bundle      check what is built, then the .app and the .dmg"
	@echo "  make dxvk        build DXVK's d3d9.dll, one per Vulkan driver, into .d9vk"
	@echo "  make kosmickrisp build the Vulkan loader and KosmicKrisp into .kosmickrisp"
	@echo "  make rometal     build ROMetal (Renderer/, see Renderer/Makefile) into .rometal"
	@echo "  make runtime     build the Wine runtime from source into .wine-runtime"
	@echo "  make clean       remove the build products"
	@echo
	@echo "Working on the app"
	@echo "  make             build $(APP_NAME).app — the fast one"
	@echo "  make run         build the .app and open it"
	@echo "  make app-no-wine build without the Wine runtime — UI work only"
	@echo "  make dmg         build the .app and the .dmg, checking nothing first"
	@echo "  make test        run the test suite"
	@echo
	@echo "The rest"
	@echo "  make restore     fetch the pinned Wine runtime into .wine-runtime"
	@echo "  make release-runtime  publish .wine-runtime as a GitHub release"
	@echo "  make update-moltenvk  move the MoltenVK pin to the latest release"
	@echo "  make steam-stub  build the Steam stub into .steam-stub"
	@echo "  make runtime-arm64  build the native arm64 Wine into .wine-runtime-arm64"
	@echo "  make sign-runtime-arm64 PROFILE=<file>  sign it, which it needs to run"
	@echo "  make app-arm64   build the .app with it (docs/wine-arm64.md)"
	@echo "  make bundle-arm64  sign and notarize it, and pack its .dmg"
	@echo "  make hot-pages-test  try Wine's Rosetta patch on this Mac"
	@echo "  make rometal-test  run ROMetal's pixel tests (D3D9 and DX7) under the Wine runtime"
	@echo "  make rometal-bench time ROMetal against DXVK on a Ragnarok-shaped load"
	@echo "  make <name>-toolchain  install what that build needs, with Homebrew"
	@echo "                   (steam-stub, dxvk, kosmickrisp)"
	@echo
	@echo "APP_OUT=<dir>      builds somewhere other than this folder."
	@echo "WINE_RUNTIME=<dir> ships a Wine tree other than .wine-runtime."
	@echo "STEAM_STUB=<dir>   ships a Steam stub other than .steam-stub."
	@echo "D9VK=<dir>         ships d3d9.dll (and kosmickrisp/d3d9.dll) other than .d9vk's."
	@echo "ROMETAL=<dir>      ships a ROMetal other than .rometal's."
	@echo "FILTER=<name>      runs only the matching tests."

validate_wine_runtime:
	@test -d "$(WINE_RUNTIME)" || (echo "Wine runtime not found at $(WINE_RUNTIME)" >&2; exit 1)
	@tools/wine-runtime/validate.sh --runtime "$(WINE_RUNTIME)"

# The native arm64 runtime, beside the x86_64 one rather than over it; see
# docs/wine-arm64.md. PROFILE names the provisioning profile the loader is
# signed with; without it the tree is built but macOS will not run it.
runtime-arm64:
	@tools/wine-runtime-arm64/build-runtime.sh --output "$(WINE_RUNTIME_ARM64)" $(if $(PROFILE),--profile "$(PROFILE)",)

sign-runtime-arm64:
	@tools/wine-runtime-arm64/sign.sh --runtime "$(WINE_RUNTIME_ARM64)" $(if $(PROFILE),--profile "$(PROFILE)",)

validate-runtime-arm64:
	@tools/wine-runtime-arm64/validate.sh --runtime "$(WINE_RUNTIME_ARM64)"

app-arm64: validate-runtime-arm64 rometal $(STEAM_STUB_EXE)
	WINE_RUNTIME="$(WINE_RUNTIME_ARM64)" ./build.sh --no-dmg

# The arm64 app and disk image to hand to someone else: signed with the Developer
# ID in the keychain and notarized with the credentials NOTARY_PROFILE names,
# which uploads both to Apple. NOTARY_PROFILE= leaves notarizing out. The
# certificate goes by its SHA-1: codesign misreads a name with an accent in it.
NOTARY_PROFILE ?= ROSilicon
bundle-arm64: validate-runtime-arm64 $(STEAM_STUB_EXE) validate_steam_stub rometal validate_rometal
	@identity="$${CODESIGN_IDENTITY:-$$(security find-identity -v -p codesigning \
	    | awk '/"Developer ID Application: / {print $$2; exit}')}"; \
	test -n "$$identity" || { echo "error: no Developer ID Application certificate in the keychain" >&2; exit 1; }; \
	WINE_RUNTIME="$(WINE_RUNTIME_ARM64)" CODESIGN_IDENTITY="$$identity" NOTARY_PROFILE="$(NOTARY_PROFILE)" ./build.sh

update-mtld3d:
	@tools/wine-runtime/update-mtld3d.sh $(if $(TAG),--tag $(TAG),)

# Moves the MoltenVK pin in runtime-lock.json; the runtime carries it once it
# is rebuilt. TAG=v1.4.2 picks a release other than the latest.
update-moltenvk:
	@tools/wine-runtime/update-moltenvk.sh $(if $(TAG),--tag $(TAG),)

restore:
	@tools/wine-runtime/restore.sh --runtime "$(WINE_RUNTIME)"

# Builds the Wine runtime from source into WINE_RUNTIME, which must not exist
# yet: several minutes on Apple Silicon, under Rosetta 2. See docs/wine-runtime.md.
runtime:
	@tools/wine-runtime/build-runtime.sh --output "$(WINE_RUNTIME)"

# The same build, named by what it produces, so `make all` asks for a runtime
# rather than for a build of one and make skips it when there already is one.
# Nothing else depends on this: `make runtime` stays the way to say "build it",
# and it still refuses a WINE_RUNTIME that exists.
$(WINE_RUNTIME)/bin/wine:
	@tools/wine-runtime/build-runtime.sh --output "$(WINE_RUNTIME)"

# Publishes WINE_RUNTIME as the GitHub release runtime-lock.json names, and
# pins it in artifact-lock.json, which is then yours to commit.
release-runtime:
	@tools/wine-runtime/release.sh --runtime "$(WINE_RUNTIME)"

# Wine's hot-pages patch against the Rosetta of this Mac, without building Wine.
hot-pages-test:
	@tools/wine-runtime/hot-pages/test.sh

update-x87sidecar:
	@tools/wine-runtime/update-x87sidecar.sh $(if $(TAG),--tag $(TAG),)

# The one real file target in here. steam_stub.exe is cross-compiled into
# .steam-stub and build.sh copies it from there, so an ordinary build never runs
# the Windows compiler: make rebuilds it when its source is newer and leaves it
# alone otherwise.
$(STEAM_STUB_EXE): $(STEAM_STUB_SRC)
	@tools/steam-stub/build.sh --output "$@"

steam-stub: $(STEAM_STUB_EXE)

# Installs the cross-compiler with Homebrew, then builds. Separate from the
# build rule, so a build reports a missing toolchain rather than installing one
# behind your back.
steam-stub-toolchain:
	@tools/steam-stub/build.sh --install --output "$(STEAM_STUB_EXE)"

validate_steam_stub:
	@tools/steam-stub/validate.sh --stub "$(STEAM_STUB)"

# The second real file target. d3d9.dll is cross-compiled into .d9vk from the
# source Packaging/D9VK/source-lock.json pins, with the patches beside it on
# top, and build.sh copies it from there. Unlike the stub this is a clone and
# several minutes of compiling, so only `make d9vk` and `make bundle` ask for
# it: make rebuilds it when a patch or the lock is newer and leaves it alone
# otherwise. There are two, one per Vulkan driver: the patched moltenvk-version
# build in .d9vk for MoltenVK, and master in .d9vk/kosmickrisp for KosmicKrisp.
$(D9VK_DLL): $(D9VK_SRC)
	@tools/d9vk/build.sh --output "$@"

$(D9VK_KK_DLL): $(D9VK_KK_SRC)
	@tools/d9vk/build.sh --lock "$(D9VK_KK_LOCK)" --output "$@"

dxvk: $(D9VK_DLL) $(D9VK_KK_DLL)

# What this target was called before, kept so older notes and muscle memory
# still work.
d9vk: dxvk

# Installs the cross-compiler, meson, ninja and glslang with Homebrew, then
# builds — separate from the build rule for the same reason the stub's is.
dxvk-toolchain:
	@tools/d9vk/build.sh --install --output "$(D9VK_DLL)"
	@tools/d9vk/build.sh --lock "$(D9VK_KK_LOCK)" --output "$(D9VK_KK_DLL)"

d9vk-toolchain: dxvk-toolchain

# ROMetal: d3d9.dll and ddraw.dll (the client's DirectX 9 and DirectX 7
# renderers), their bridge rometal.dll and the Metal unixlib rometal.so, all
# from Renderer/, whose own Makefile builds and tests it. A couple of
# seconds, and nothing to clone. Always handed to it: it decides what is
# out of date.
rometal:
	@$(MAKE) --no-print-directory -C Renderer ROMETAL="$(ROMETAL)"

# Its own test clients, never the game: they draw what Ragnarok draws and
# check the pixels they read back. Needs .wine-runtime.
rometal-test:
	@$(MAKE) --no-print-directory -C Renderer test ROMETAL="$(ROMETAL)"

rometal-bench:
	@$(MAKE) --no-print-directory -C Renderer bench ROMETAL="$(ROMETAL)"

validate_d9vk:
	@tools/d9vk/validate.sh --d9vk "$(D9VK)"
	@tools/d9vk/validate.sh --d9vk "$(D9VK)/kosmickrisp"

validate_rometal:
	@$(MAKE) --no-print-directory -C Renderer validate ROMETAL="$(ROMETAL)"

# The Vulkan loader and KosmicKrisp, x86_64, from the Mesa and Khronos sources
# Packaging/KosmicKrisp/source-lock.json pins. They are runtime inputs rather
# than something build.sh copies: `make runtime` takes them from here the first
# time, and from the published runtime it builds on after that — see
# docs/kosmickrisp.md. A few minutes, most of them Mesa.
$(KOSMICKRISP_DYLIB): $(KOSMICKRISP_SRC)
	@tools/kosmickrisp/build.sh --output "$(KOSMICKRISP)"

kosmickrisp: $(KOSMICKRISP_DYLIB)

# Installs LLVM, libclc, SPIRV-LLVM-Translator, meson, cmake and uv with
# Homebrew, then builds.
kosmickrisp-toolchain:
	@tools/kosmickrisp/build.sh --install --output "$(KOSMICKRISP)"

# The whole thing to hand to someone else: the runtime checked against the lock,
# the stub and DXVK built and checked over, then the .app and the .dmg holding
# it. Each is named before the check that reads it, so a first bundle builds
# them rather than failing on their absence. Building DXVK here is what keeps a
# release off the checked-in fallback that an ordinary `make` is allowed to use.
bundle: validate_wine_runtime $(STEAM_STUB_EXE) validate_steam_stub \
        $(D9VK_DLL) $(D9VK_KK_DLL) validate_d9vk rometal validate_rometal dmg
