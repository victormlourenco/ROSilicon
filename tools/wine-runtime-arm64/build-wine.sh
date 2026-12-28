#!/usr/bin/env bash
# Builds the pinned Wine as an arm64 host with aarch64, ARM64EC (which hosts
# x86-64 programs) and i386 Windows modules, from the commit and the patches in Packaging/WineRuntimeArm64.
#
#     build-wine.sh --work PATH [--jobs COUNT]
#
# Installs into PATH/install. Nothing here needs Rosetta. The loader comes out
# signed ad hoc, which macOS kills at launch; sign.sh is what makes it run.
#
# The configure options follow Mach9's bin/build-wine.sh
# (https://github.com/athei/mach9), Copyright (c) Alexander Theißen, zlib license.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"

work="" jobs="$(sysctl -n hw.logicalcpu)"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --work) work="${2:?}"; shift 2 ;;
    --jobs) jobs="${2:?}"; shift 2 ;;
    *) die "usage: build-wine.sh --work PATH [--jobs COUNT]" ;;
  esac
done
[[ -n "$work" ]] || die "--work is required"
[[ "$(uname -m)" == arm64 ]] || die "the arm64 runtime is built on Apple Silicon"
require git make flex pkg-config
export PATH="$brew_prefix/opt/bison/bin:$PATH"
export PKG_CONFIG_PATH="$brew_prefix/lib/pkgconfig:$brew_prefix/share/pkgconfig"
[[ "$(bison --version | head -1)" != *" 2."* ]] || die "bison 3 is required: brew install bison"
pkg-config --exists freetype2 gnutls || die "brew install freetype gnutls"
mkdir -p "$work"
work="$(cd "$work" && pwd)"
fetch_mingw

source="$work/wine-source" build="$work/wine-build" install="$work/install"
rm -rf "$build" "$install"
fetch_commit "$(lock .wine.repository)" "$(lock .wine.commit)" "$source"
git -C "$source" reset --quiet --hard
git -C "$source" clean -fdxq
for patch in "$packaging"/patches/*.patch; do
  git -C "$source" apply --whitespace=nowarn "$patch" || die "$(basename "$patch") does not apply"
done

# Wine dlopen()s these by the name configure records. A path from the module
# that asks, not a leaf name: the hardened runtime the loader is signed with
# drops DYLD_LIBRARY_PATH.
sonames=()
for package in freetype gnutls; do
  id="$(otool -D "$brew_prefix/opt/$package/lib/lib$package.dylib" | awk 'NR == 2 {print $1}')"
  [[ -n "$id" ]] || die "no lib$package.dylib under $brew_prefix"
  sonames+=("ac_cv_lib_soname_$package=@loader_path/../../external/${id##*/}")
done

mkdir -p "$build"
cd "$build"
step "configuring Wine $(lock .wine.version)"
"$source/configure" \
  --prefix="$install" --host=aarch64-apple-darwin \
  --enable-archs=arm64ec,aarch64,i386 --with-mingw="$mingw/bin/clang" --disable-tests \
  --with-coreaudio --with-freetype --with-gnutls \
  --without-alsa --without-capi --without-cups --without-dbus --without-ffmpeg \
  --without-fontconfig --without-gettext --without-gphoto --without-gssapi \
  --without-gstreamer --without-hwloc --without-inotify --without-krb5 \
  --without-netapi --without-opencl --without-opengl --without-oss --without-pcap \
  --without-pcsclite --without-pulse --without-sane --without-sdl --without-udev \
  --without-usb --without-v4l2 --without-vulkan --without-wayland --without-x \
  CC="clang -arch arm64" CFLAGS="-O2" CROSSCFLAGS="-O2" \
  CPPFLAGS="-I$brew_prefix/include" LDFLAGS="-L$brew_prefix/lib" \
  CODESIGN_IDENTITY=- PROVISIONING_PROFILE= \
  "${sonames[@]}" > "$work/configure.log" 2>&1 || { tail -30 "$work/configure.log" >&2; exit 1; }
for name in FREETYPE GNUTLS; do
  grep -q "^#define SONAME_LIB$name \"@loader_path/../../external/" include/config.h \
    || die "configure did not take SONAME_LIB$name; see $work/configure.log"
done
# ROMetal draws straight onto Metal, so the runtime carries no Vulkan driver.
! grep -q '^#define SONAME_LIBVULKAN' include/config.h || die "configure found a Vulkan library"

step "building Wine with $jobs jobs"
make -j "$jobs" > "$work/make.log" 2>&1 || { grep -nE 'error|Error' "$work/make.log" | tail -30 >&2; exit 1; }
make install-lib > "$work/install.log" 2>&1 || { tail -30 "$work/install.log" >&2; exit 1; }
[[ -x "$install/lib/wine/$unix_dir/wine.app/Contents/MacOS/wine" ]] || die "make install left no wine.app"
step "Wine is in $install"
