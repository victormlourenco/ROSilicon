#!/usr/bin/env bash
# Checks an arm64 runtime over.
#
#     validate.sh --runtime PATH [--unsigned]
#
# --unsigned stops before the signature and the launch, for a tree sign.sh has
# not seen. Without it the loader has to start: that is the one check that says
# macOS accepted the entitlement.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"

runtime="" signed=1
while [[ $# -gt 0 ]]; do
  case "$1" in
    --runtime) runtime="${2:?}"; shift 2 ;;
    --unsigned) signed=0; shift ;;
    *) die "usage: validate.sh --runtime PATH [--unsigned]" ;;
  esac
done
[[ -d "$runtime" ]] || die "no runtime at $runtime"
cmp -s "$manifest" "$runtime/share/wowsilicon/runtime-lock.json" || die "the runtime's lock is not this checkout's"

app="$runtime/lib/wine/$unix_dir/wine.app"
for path in bin/wine bin/wineserver "lib/wine/$unix_dir/wine.app/Contents/MacOS/wine" \
            "lib/wine/$unix_dir/ntdll.so" "lib/wine/$unix_dir/winemac.so" "lib/wine/$unix_dir/libwow64fex.so" \
            "lib/wine/$unix_dir/libarm64ecfex.so" "lib/wine/$pe_dir/xtajit64.dll" \
            "lib/wine/$pe_dir/ntdll.dll" "lib/wine/$pe_dir/wow64.dll" "lib/wine/$pe_dir/xtajit.dll" \
            lib/wine/i386-windows/ntdll.dll; do
  [[ -e "$runtime/$path" ]] || die "missing $path"
done

[[ ! -e "$runtime/lib/external/libMoltenVK.dylib" ]] || die "carries MoltenVK; build the runtime again"

[[ "$(readlink "$runtime/bin/wine")" == "../lib/wine/$unix_dir/wine.app/Contents/MacOS/wine" ]] \
  || die "bin/wine does not lead to the loader in wine.app"

while IFS= read -r -d '' file; do
  [[ "$(file -b "$file")" == Mach-O* ]] || continue
  [[ "$(lipo -archs "$file")" == *arm64* ]] || die "not arm64: $file"
  while read -r dependency; do
    # otool lists a library's own name among what it loads.
    [[ "${dependency##*/}" != "${file##*/}" ]] || continue
    case "$dependency" in
      /System/Library/*|/usr/lib/*) ;;
      @loader_path/*) [[ -e "$(dirname "$file")/${dependency#@loader_path/}" ]] || die "$file needs $dependency" ;;
      @rpath/*)
        found=""
        while read -r rpath; do
          [[ "$rpath" == @loader_path* ]] || continue
          [[ ! -e "$(dirname "$file")${rpath#@loader_path}/${dependency#@rpath/}" ]] || found=1
        done < <(otool -l "$file" | awk '$2 == "LC_RPATH" {r=1} r && $1 == "path" {print $2; r=0}')
        [[ -n "$found" ]] || die "$file needs $dependency, which none of its rpaths leads to" ;;
      *) die "$file depends on $dependency, outside the runtime" ;;
    esac
  done < <(otool -L "$file" | awk 'NR > 1 && $1 !~ /:$/ {print $1}')
done < <(find "$runtime" -type f -print0)

# Wine builds a stub xtajit64.dll of its own, which runs nothing.
cmp -s "$runtime/lib/wine/$pe_dir/xtajit64.dll" "$runtime/lib/wine/$pe_dir/libarm64ecfex.dll" \
  || die "xtajit64.dll is not FEX; x86-64 programs would not run"

# What ROMetal draws through, and what makes HTTPS work.
nm -gU "$runtime/lib/wine/$unix_dir/winemac.so" | grep -q ' _macdrv_functions$' \
  || die "winemac.so exports no macdrv_functions; ROMetal cannot draw"
strings -a "$runtime/lib/wine/$unix_dir/secur32.so" | grep gnutls_global_init >/dev/null \
  || die "secur32 was built without GnuTLS"
[[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleName' "$app/Contents/Info.plist")" == ROSilicon ]] \
  || die "the loader is not named ROSilicon"

if [[ "$signed" == 1 ]]; then
  codesign --verify --strict "$app" || die "wine.app does not verify"
  codesign -d --entitlements - --xml "$app" 2>/dev/null | grep -q cross-architecture-support \
    || die "wine.app lacks the cross-architecture entitlement; run sign.sh"
  "$runtime/bin/wine" --version >/dev/null || die "macOS refused to run the loader"
fi
step "validated $runtime"
