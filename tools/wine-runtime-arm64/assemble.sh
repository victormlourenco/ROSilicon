#!/usr/bin/env bash
# Assembles the arm64 runtime from what build-wine.sh and build-fex.sh left.
#
#     assemble.sh --work PATH --output PATH
#
# --output must not exist. On top of the installed Wine it adds FEX, MoltenVK,
# FreeType and GnuTLS with what they depend on, and the lock. Signs nothing
# for good: sign.sh does, once everything is in place.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"

work="" output=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --work) work="${2:?}"; shift 2 ;;
    --output) output="${2:?}"; shift 2 ;;
    *) die "usage: assemble.sh --work PATH --output PATH" ;;
  esac
done
[[ -n "$work" && -n "$output" ]] || die "--work and --output are required"
[[ ! -e "$output" ]] || die "output already exists: $output"
require curl install_name_tool otool codesign lipo
install="$work/install" fex="$work/fex-dist"
[[ -d "$install/lib/wine/$unix_dir/wine.app" ]] || die "no Wine in $install: run build-wine.sh"
for name in libwow64fex libarm64ecfex; do
  [[ -f "$fex/$name.dll" && -f "$fex/$name.so" ]] || die "no $name in $fex: run build-fex.sh"
done

step "copying Wine"
mkdir -p "$output/share"
ditto "$install/bin" "$output/bin"
ditto "$install/lib" "$output/lib"
ditto "$install/share/wine" "$output/share/wine"

# Wine installs a bin/wine of its own that loads ntdll.so itself, outside
# wine.app and so without its entitlements. Links lead to the signed loader.
rm -f "$output/bin/wine" "$output/lib/wine/$unix_dir/wine"
ln -s wine.app/Contents/MacOS/wine "$output/lib/wine/$unix_dir/wine"
ln -s "../lib/wine/$unix_dir/wine.app/Contents/MacOS/wine" "$output/bin/wine"

step "adding FEX"
# Wine asks for the emulators by the names Windows on Arm gives its own: xtajit
# for i386, xtajit64 for x86-64 (over the stub Wine builds under that name).
cp "$fex/libwow64fex.dll" "$output/lib/wine/$pe_dir/libwow64fex.dll"
cp "$fex/libwow64fex.dll" "$output/lib/wine/$pe_dir/xtajit.dll"
cp "$fex/libarm64ecfex.dll" "$output/lib/wine/$pe_dir/libarm64ecfex.dll"
cp "$fex/libarm64ecfex.dll" "$output/lib/wine/$pe_dir/xtajit64.dll"
cp "$fex/libwow64fex.so" "$fex/libarm64ecfex.so" "$output/lib/wine/$unix_dir/"

external="$output/lib/external"
mkdir -p "$external"

step "adding MoltenVK"
asset="$(lock .moltenvk.asset)"
archive="$cache/moltenvk-$(lock .moltenvk.version)-$asset"
mkdir -p "$cache"
[[ -f "$archive" ]] || curl -fL --retry 3 --progress-bar -o "$archive" \
  "https://github.com/$(lock .moltenvk.repository)/releases/download/$(lock .moltenvk.version)/$asset"
verify_sha256 "$archive" "$(lock .moltenvk.assetSha256)"
"$repo_root/tools/wine-runtime/prepare-moltenvk.sh" --arch arm64 \
  --archive "$archive" --work "$work/moltenvk" --output "$external/libMoltenVK.dylib"

step "adding FreeType and GnuTLS"
# Breadth first from the two Wine names, following every Homebrew dependency.
queue=()
for package in freetype gnutls; do
  queue+=("$(otool -D "$brew_prefix/opt/$package/lib/lib$package.dylib" | awk 'NR == 2 {print $1}')")
done
while (( ${#queue[@]} )); do
  library="${queue[0]}"; queue=("${queue[@]:1}")
  name="${library##*/}"
  [[ ! -e "$external/$name" ]] || continue
  cp -L "$library" "$external/$name"
  chmod u+w "$external/$name"
  while read -r dependency; do
    [[ "${dependency##*/}" != "$name" ]] || continue
    case "$dependency" in
      "$brew_prefix"/*) queue+=("$dependency") ;;
      # Some formulas (brotli) name a library from their own folder this way.
      @rpath/*|@loader_path/*) queue+=("$(dirname "$(realpath "$library")")/${dependency##*/}") ;;
      *) continue ;;
    esac
    install_name_tool -change "$dependency" "@loader_path/${dependency##*/}" "$external/$name" 2>/dev/null
  done < <(otool -L "$external/$name" | awk 'NR > 1 {print $1}')
  install_name_tool -id "@loader_path/$name" "$external/$name" 2>/dev/null
  codesign --force --sign - "$external/$name" 2>/dev/null
done

mkdir -p "$output/share/wowsilicon" "$output/share/licenses"
cp "$manifest" "$output/share/wowsilicon/runtime-lock.json"
cp "$fex/LICENSE" "$output/share/licenses/FEX.txt"
step "assembled $output"
