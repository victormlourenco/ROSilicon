#!/usr/bin/env bash
# Builds FEX, the emulator that runs x86 code inside arm64 Wine:
#
#   libwow64fex.dll    the aarch64 PE Wine loads for i386 code, as xtajit.dll
#   libarm64ecfex.dll  the ARM64EC PE it loads for x86-64 code, as xtajit64.dll
#   libwow64fex.so, libarm64ecfex.so   their macOS halves
#
#     build-fex.sh --work PATH [--jobs COUNT]
#
# Leaves them in PATH/fex-dist. The client is 32-bit, but GameGuard
# ships an x86-64 monitor (GameMon64.des) beside it, so both are built.
#
# The recipe follows Mach9's bin/build-fex.sh (https://github.com/athei/mach9),
# Copyright (c) Alexander Theißen, zlib license.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"

work="" jobs="$(sysctl -n hw.logicalcpu)"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --work) work="${2:?}"; shift 2 ;;
    --jobs) jobs="${2:?}"; shift 2 ;;
    *) die "usage: build-fex.sh --work PATH [--jobs COUNT]" ;;
  esac
done
[[ -n "$work" ]] || die "--work is required"
require cmake ninja git
mkdir -p "$work"
work="$(cd "$work" && pwd)"
fetch_mingw
export PATH="$PATH:$mingw/bin"

source="$work/fex-source" dist="$work/fex-dist"
fetch_commit "$(lock .fex.repository)" "$(lock .fex.commit)" "$source"
git -C "$source" submodule update --quiet --init --recursive --depth 1

for half in wow64 arm64ec; do
triple=aarch64-w64-mingw32
[[ "$half" == wow64 ]] || triple=arm64ec-w64-mingw32
step "FEX, the Windows half: $half"
cmake -S "$source" -B "$work/fex-$half" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$source/Data/CMake/toolchain_mingw.cmake" \
  -DMINGW_TRIPLE="$triple" -DCMAKE_INSTALL_LIBDIR="lib/wine/$pe_dir" \
  -DENABLE_LTO=False -DENABLE_ASSERTIONS=False -DENABLE_JEMALLOC_GLIBC_ALLOC=False \
  -DBUILD_TESTING=False -DTUNE_ARCH=generic -DTUNE_CPU=none -DRANGES_NATIVE=OFF \
  -DENABLE_CCACHE=OFF >/dev/null
cmake --build "$work/fex-$half" -j "$jobs"
done

step "FEX, the macOS half"
cmake -S "$source/Source/Windows/UnixLib" -B "$work/fex-unixlib" -G Ninja \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ \
  -DCMAKE_OSX_ARCHITECTURES=arm64 -DCMAKE_OSX_DEPLOYMENT_TARGET="$min_macos" \
  -DCMAKE_INSTALL_LIBDIR="lib/wine/$unix_dir" >/dev/null
cmake --build "$work/fex-unixlib" -j "$jobs"

# DESTDIR rather than --prefix alone: FEX also installs to an absolute path.
rm -rf "$work/fex-install" "$dist"
for half in wow64 arm64ec unixlib; do
  DESTDIR="$work/fex-install" cmake --install "$work/fex-$half" --prefix / >/dev/null
done
mkdir -p "$dist"
cp "$work/fex-install/lib/wine/$pe_dir"/lib{wow64,arm64ec}fex.dll \
   "$work/fex-install/lib/wine/$unix_dir"/lib{wow64,arm64ec}fex.so "$dist/"
cp "$source/LICENSE" "$dist/LICENSE"
step "FEX is in $dist"
