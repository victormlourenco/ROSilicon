#!/usr/bin/env bash
# Compile the geometry and switching code from winemac and win32u without a
# window, running Wine, or requiring a Wine checkout.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
patches="$here/../../../Packaging/WineRuntime/patches"
work="$(mktemp -d "${TMPDIR:-/tmp}/rosilicon-fullscreen.XXXXXX")"
trap 'rm -rf "$work"' EXIT

cd "$work"
# TMPDIR may be inside a checkout. Anchor git apply here so it cannot
# discover a parent repository and silently skip the header.
git init --quiet
git apply --include=dlls/winemac.drv/cocoa_fullscreen.h \
          --include=dlls/winemac.drv/cocoa_restore.h \
          --include=include/wine/rosilicon_fullscreen.h "$patches"/*.patch
xcrun clang -Wall -Wextra -Werror -I dlls/winemac.drv \
    "$here/test_fullscreen.c" -framework CoreGraphics -o test_fullscreen
./test_fullscreen
xcrun clang -Wall -Wextra -Werror -fobjc-arc -I dlls/winemac.drv -I include \
    "$here/test_restore.m" -framework Foundation -o test_restore
./test_restore
