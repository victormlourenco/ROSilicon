#!/usr/bin/env bash
# Test the actual Wine patch without starting Wine or registering a Dock tile.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../../.." && pwd)"
patches="$repo/Packaging/WineRuntime/patches"
work="$(mktemp -d "${TMPDIR:-/tmp}/rosilicon-dock.XXXXXX")"
trap 'rm -r "$work"' EXIT
cd "$work"
git init --quiet
git apply --include=include/wine/rosilicon_dock.h "$patches"/*.patch
xcrun clang -Wall -Wextra -Werror -I include/wine "$here/test_dock.c" -o test_dock
./test_dock

# Package a harmless executable as if it were the Wine loader. No game files
# or GUI launches are needed to verify the bundle names and icon selection.
resources="$work/Example App.app/Contents/Resources"
root="$resources/Wine/lib/wine/x86_64-unix"
mkdir -p "$root"
cp test_dock "$root/wine"
swift "$repo/makeicon.swift" "$resources/ROSilicon.icns" "$repo/ROSilicon.icon"
unset RO_DOCK_ICONS
"$here/bundle.sh" "$resources" 1.0

check_bundle() {
    local name="$1" role="$2" key
    local contents="$root/$name.app/Contents"
    [[ -x "$contents/MacOS/$name" ]]
    for key in CFBundleName CFBundleDisplayName CFBundleExecutable; do
        [[ "$(plutil -extract "$key" raw "$contents/Info.plist")" == "$name" ]]
    done
    [[ "$(plutil -extract CFBundleIdentifier raw "$contents/Info.plist")" == "com.rosilicon.wine.$role" ]]
    [[ "$(plutil -extract CFBundleIconFile raw "$contents/Info.plist")" == AppIcon.icns ]]
    if [[ "$role" == game ]]; then
        [[ "$(plutil -extract LSApplicationCategoryType raw -expect string "$contents/Info.plist")" == public.app-category.games ]]
        [[ "$(plutil -extract LSSupportsGameMode raw -expect bool "$contents/Info.plist")" == true ]]
    else
        for key in LSApplicationCategoryType LSSupportsGameMode; do
            if plutil -extract "$key" raw "$contents/Info.plist" >/dev/null 2>&1; then
                echo "Unexpected $key in $name" >&2
                exit 1
            fi
        done
    fi
    [[ -s "$contents/Resources/AppIcon.icns" && ! -L "$contents/Resources/AppIcon.icns" ]]
    cmp "$resources/ROSilicon.icns" "$contents/Resources/AppIcon.icns"
}

check_bundle "Patch Client" updater
check_bundle "Ragnarok Setup" setup
check_bundle "Ragnarok" game
echo "Bundle names, identifiers, Game Mode settings and default ROSilicon icons passed."
