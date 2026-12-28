# A thin wrapper over build.sh, which does the real work. The script cds to its
# own folder and swift build already tracks what needs recompiling, so nearly
# every target here is phony: make chooses nothing, it only names the builds.
# The Steam stub and the Wine runtime are the exceptions — see their rules.
#
# APP_OUT builds somewhere other than this folder, the same as it does for
# build.sh:  make APP_OUT=/tmp/ro dmg
#
# WINE_RUNTIME, ROMETAL and STEAM_STUB point at the folders holding what the app
# ships; build.sh copies each into ROSilicon.app/Contents/Resources.

APP_NAME := ROSilicon
OUT      := $(or $(APP_OUT),.)
WINE_RUNTIME ?= $(CURDIR)/.wine-runtime-arm64
STEAM_STUB   ?= $(CURDIR)/.steam-stub
ROMETAL      ?= $(CURDIR)/.rometal

STEAM_STUB_EXE := $(STEAM_STUB)/steam_stub.exe
STEAM_STUB_SRC := tools/steam-stub/steam_stub.c tools/steam-stub/build.sh

# build.sh reads these out of the environment; unset and empty both mean "here".
export APP_OUT WINE_RUNTIME STEAM_STUB ROMETAL

.DEFAULT_GOAL := app
.PHONY: all app app-no-wine dmg bundle run test clean help \
        runtime sign-runtime validate_wine_runtime \
        steam-stub steam-stub-toolchain validate_steam_stub \
        rometal rometal-test rometal-bench validate_rometal

# --- The app -----------------------------------------------------------------

# Everything the app ships, then the app and the disk image to hand out.
#
# The runtime is built only when there is none: build-runtime.sh refuses a
# WINE_RUNTIME that already exists. An older one is not replaced by the revision
# this checkout locks — `bundle` then stops, since the tree does not match the
# lock. Move .wine-runtime-arm64 aside and run `make runtime` for that.
#
# Recursive make rather than prerequisites, so the order holds under `make -j`.
all:
	$(MAKE) $(WINE_RUNTIME)/bin/wine
	$(MAKE) bundle

# Note this is not what ./build.sh on its own does — that packs a .dmg too.
# Laying the disk image out drives the Finder and takes a while, so the bare
# .app is the default for the edit-build-run loop.
app: validate_wine_runtime rometal $(STEAM_STUB_EXE)
	./build.sh --no-dmg

# The same, minus the Wine runtime: seconds quicker and enough for work on the
# UI, but the app it builds cannot install.
app-no-wine: rometal $(STEAM_STUB_EXE)
	./build.sh --no-dmg --no-wine

# The .app and a .dmg named after VERSION, signed ad hoc: for this Mac.
dmg: validate_wine_runtime rometal $(STEAM_STUB_EXE)
	./build.sh

# The .app and the .dmg to hand to someone else: checked over, signed with the
# Developer ID in the keychain and notarized with the credentials NOTARY_PROFILE
# names, which uploads both to Apple. NOTARY_PROFILE= leaves notarizing out. The
# certificate goes by its SHA-1: codesign misreads a name with an accent in it.
NOTARY_PROFILE ?= ROSilicon
bundle: validate_wine_runtime validate_steam_stub validate_rometal
	@identity="$${CODESIGN_IDENTITY:-$$(security find-identity -v -p codesigning \
	    | awk '/"Developer ID Application: / {print $$2; exit}')}"; \
	test -n "$$identity" || { echo "error: no Developer ID Application certificate in the keychain" >&2; exit 1; }; \
	CODESIGN_IDENTITY="$$identity" NOTARY_PROFILE="$(NOTARY_PROFILE)" ./build.sh

run: app
	open "$(OUT)/$(APP_NAME).app"

# The suite is swift-testing, so it builds the package on its own and never
# needs the .app. FILTER narrows it down to the tests whose names match:
#     make FILTER=Downloader test
test:
	swift test $(if $(FILTER),--filter "$(FILTER)",)

# --- The Wine runtime --------------------------------------------------------

# Builds it from source into WINE_RUNTIME, which must not exist yet; see
# docs/wine-runtime.md. PROFILE names the provisioning profile the loader is
# signed with, the one in profile/ unless told otherwise; without any the tree
# is built but macOS will not run it.
PROFILE ?= $(or $(ROSILICON_WINE_PROFILE),$(firstword $(wildcard $(CURDIR)/profile/*.provisionprofile)))
runtime:
	@tools/wine-runtime-arm64/build-runtime.sh --output "$(WINE_RUNTIME)" $(if $(PROFILE),--profile "$(PROFILE)",)

# The same build, named by what it produces, so `make all` skips it when there
# already is one.
$(WINE_RUNTIME)/bin/wine:
	@$(MAKE) --no-print-directory runtime

sign-runtime:
	@test -n "$(PROFILE)" || { echo "error: no .provisionprofile in profile/; put one there or pass PROFILE=<file>" >&2; exit 1; }
	@tools/wine-runtime-arm64/sign.sh --runtime "$(WINE_RUNTIME)" $(if $(PROFILE),--profile "$(PROFILE)",)

validate_wine_runtime:
	@test -d "$(WINE_RUNTIME)" || { echo "error: no Wine runtime at $(WINE_RUNTIME); run 'make runtime'" >&2; exit 1; }
	@tools/wine-runtime-arm64/validate.sh --runtime "$(WINE_RUNTIME)"

# --- The Steam stub ----------------------------------------------------------

# Cross-compiled into .steam-stub, and copied from there by build.sh, so an
# ordinary build never runs the Windows compiler: make rebuilds it when its
# source is newer and leaves it alone otherwise.
$(STEAM_STUB_EXE): $(STEAM_STUB_SRC)
	@tools/steam-stub/build.sh --output "$@"

steam-stub: $(STEAM_STUB_EXE)

# Installs the cross-compiler with Homebrew, then builds. Separate from the
# build rule, so a build reports a missing toolchain rather than installing one
# behind your back.
steam-stub-toolchain:
	@tools/steam-stub/build.sh --install --output "$(STEAM_STUB_EXE)"

validate_steam_stub: $(STEAM_STUB_EXE)
	@tools/steam-stub/validate.sh --stub "$(STEAM_STUB)"

# --- ROMetal -----------------------------------------------------------------

# The renderer in Renderer/, whose own Makefile builds and tests it. A couple of
# seconds, and nothing to clone. Always handed to it: it decides what is out of
# date.
rometal:
	@$(MAKE) --no-print-directory -C Renderer ROMETAL="$(ROMETAL)"

# Its own test clients, never the game: they draw what Ragnarok draws and
# check the pixels they read back. Needs the Wine runtime.
rometal-test:
	@$(MAKE) --no-print-directory -C Renderer test ROMETAL="$(ROMETAL)"

rometal-bench:
	@$(MAKE) --no-print-directory -C Renderer bench ROMETAL="$(ROMETAL)"

validate_rometal: rometal
	@$(MAKE) --no-print-directory -C Renderer validate ROMETAL="$(ROMETAL)"

# --- The rest ----------------------------------------------------------------

# The build products, every one of them gitignored — the Wine runtime and the
# sources it is built from (.build) included, so `make runtime` can start over,
# which is slow. Only this folder's copies go: a WINE_RUNTIME, STEAM_STUB or
# ROMETAL pointed elsewhere is left alone.
clean:
	rm -rf .build .wine-runtime-arm64 .steam-stub .rometal .rometal-build \
	    "$(OUT)/$(APP_NAME).app" "$(OUT)"/$(APP_NAME)-*.dmg

help:
	@echo "The main ones"
	@echo "  make             build $(APP_NAME).app — the fast one"
	@echo "  make run         build the .app and open it"
	@echo "  make runtime     build the Wine runtime, and sign it with the profile in profile/"
	@echo "  make bundle      check everything, sign and notarize it, pack the .dmg"
	@echo "  make all         the runtime when there is none, then bundle"
	@echo "  make clean       remove the build products"
	@echo
	@echo "The rest"
	@echo "  make app-no-wine build without the Wine runtime — UI work only"
	@echo "  make dmg         build the .app and the .dmg, signed for this Mac only"
	@echo "  make test        run the test suite"
	@echo "  make sign-runtime  sign the runtime again, or one built without a profile"
	@echo "  make rometal     build ROMetal (Renderer/, see Renderer/Makefile)"
	@echo "  make rometal-test  run its pixel tests (D3D9 and DX7) under the Wine runtime"
	@echo "  make rometal-bench time it on a Ragnarok-shaped load"
	@echo "  make steam-stub  build the Steam stub"
	@echo "  make steam-stub-toolchain  install what that needs, with Homebrew"
	@echo
	@echo "APP_OUT=<dir>      builds somewhere other than this folder."
	@echo "WINE_RUNTIME=<dir> uses a Wine tree other than .wine-runtime-arm64."
	@echo "STEAM_STUB=<dir>   ships a Steam stub other than .steam-stub's."
	@echo "ROMETAL=<dir>      ships a ROMetal other than .rometal's."
	@echo "PROFILE=<file>     signs the runtime with a profile other than profile/'s."
	@echo "FILTER=<name>      runs only the matching tests."
