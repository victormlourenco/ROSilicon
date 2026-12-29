#!/usr/bin/env bash
set -euo pipefail

usage() {
  echo "Usage: $0 --runtime PATH" >&2
  exit 1
}

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "$script_dir/../.." && pwd)"
manifest="$repo_root/Packaging/WineRuntime/runtime-lock.json"
runtime=""

while [[ $# -gt 0 ]]; do
  case "$1" in
    --runtime)
      [[ $# -ge 2 ]] || usage
      runtime="$2"
      shift 2
      ;;
    *)
      usage
      ;;
  esac
done

[[ -n "$runtime" ]] || usage

for command in file jq nm otool shasum strings; do
  command -v "$command" >/dev/null 2>&1 || {
    echo "Required validation command not found: $command" >&2
    exit 1
  }
done

[[ -d "$runtime" ]] || {
  echo "Runtime directory not found: $runtime" >&2
  exit 1
}

embedded_manifest="$runtime/share/wowsilicon/runtime-lock.json"
[[ -f "$embedded_manifest" ]] || {
  echo "Embedded runtime lock not found: $embedded_manifest" >&2
  exit 1
}

cmp -s "$manifest" "$embedded_manifest" || {
  echo "Embedded runtime lock does not match the repository lock." >&2
  exit 1
}

for executable in "$runtime/bin/wine" "$runtime/bin/wineserver"; do
  [[ -x "$executable" ]] || {
    echo "Required runtime executable is missing: $executable" >&2
    exit 1
  }
  file "$executable" | grep -q 'x86_64' || {
    echo "Runtime executable does not support x86_64: $executable" >&2
    exit 1
  }
done

for module_root in \
  "$runtime/lib/wine/i386-windows" \
  "$runtime/lib/wine/x86_64-windows" \
  "$runtime/lib/wine/x86_64-unix"; do
  [[ -d "$module_root" && -n "$(find "$module_root" -type f -print -quit)" ]] || {
    echo "Required Wine module tree is empty or missing: $module_root" >&2
    exit 1
  }
done

jq -r '.overlays | to_entries[].value[] | [(.assembledSha256 // .sha256), .destination] | @tsv' "$manifest" |
  while IFS=$'\t' read -r expected destination; do
    path="$runtime/$destination"
    [[ -f "$path" ]] || {
      echo "Pinned runtime file is missing: $path" >&2
      exit 1
    }
    actual="$(shasum -a 256 "$path" | awk '{print $1}')"
    [[ "$actual" == "$expected" ]] || {
      echo "Assembled checksum mismatch: $path" >&2
      echo "Expected: $expected" >&2
      echo "Actual:   $actual" >&2
      exit 1
    }
  done

mach_o_list="$(mktemp /tmp/wowsilicon-mach-o.XXXXXX)"
cleanup() {
  rm -f "$mach_o_list"
}
trap cleanup EXIT

find "$runtime" -type f -print0 | xargs -0 file | grep 'Mach-O' | cut -d: -f1 > "$mach_o_list"
[[ -s "$mach_o_list" ]] || {
  echo "Runtime contains no Mach-O files." >&2
  exit 1
}

resolve_dependency() {
  local binary="$1"
  local dependency="$2"
  local binary_dir
  binary_dir="$(dirname "$binary")"

  case "$dependency" in
    /System/Library/*|/usr/lib/*)
      return 0
      ;;
    @loader_path/*)
      [[ -e "$binary_dir/${dependency#@loader_path/}" ]]
      return
      ;;
    @executable_path/*)
      [[ -e "$runtime/bin/${dependency#@executable_path/}" ]]
      return
      ;;
    @rpath/*)
      local suffix="${dependency#@rpath/}"
      local rpath
      for rpath in $(otool -l "$binary" | awk '
        $1 == "cmd" && $2 == "LC_RPATH" { reading = 1; next }
        reading && $1 == "path" { print $2; reading = 0 }
      '); do
        rpath="${rpath//@loader_path/$binary_dir}"
        rpath="${rpath//@executable_path/$runtime/bin}"
        if [[ -e "$rpath/$suffix" ]]; then
          return 0
        fi
      done
      return 1
      ;;
    *)
      return 1
      ;;
  esac
}

while IFS= read -r binary; do
  file "$binary" | grep -q 'x86_64' || {
    echo "Mach-O file does not support x86_64: $binary" >&2
    exit 1
  }

  while IFS= read -r rpath; do
    case "$rpath" in
      @loader_path*|@executable_path*) ;;
      *)
        echo "Non-relocatable RPATH in $binary: $rpath" >&2
        exit 1
        ;;
    esac
  done < <(otool -l "$binary" | awk '
    $1 == "cmd" && $2 == "LC_RPATH" { reading = 1; next }
    reading && $1 == "path" { print $2; reading = 0 }
  ')

  while IFS= read -r dependency; do
    resolve_dependency "$binary" "$dependency" || {
      echo "Unresolved dependency in $binary: $dependency" >&2
      exit 1
    }
  done < <(otool -l "$binary" | awk '
    $1 == "cmd" && ($2 == "LC_LOAD_DYLIB" || $2 == "LC_LOAD_WEAK_DYLIB" ||
      $2 == "LC_REEXPORT_DYLIB" || $2 == "LC_LOAD_UPWARD_DYLIB") { reading = 1; next }
    reading && $1 == "name" { print $2; reading = 0 }
  ')
done < "$mach_o_list"

# A weak import still crashes on macOS < 27 when Wine calls it unconditionally.
ntdll_imports="$(nm -uj "$runtime/lib/wine/x86_64-unix/ntdll.so")"
if grep -Fxq '_pipe2' <<< "$ntdll_imports"; then
  echo "Wine ntdll imports pipe2, which requires macOS 27. Rebuild with ac_cv_func_pipe2=no." >&2
  exit 1
fi

# Clang can inline the registry lookup and split its key into wide constants.
# Check the driver's flag and Cocoa selector alongside the launcher's feature.
mac_driver="$runtime/lib/wine/x86_64-unix/winemac.so"
jq -e '.features | type == "array" and index("ForceNativeFullscreen") != null' "$embedded_manifest" >/dev/null || {
  echo "The runtime lock does not advertise ForceNativeFullscreen." >&2
  exit 1
}
if ! nm -jU "$mac_driver" | grep -Fx '_force_native_fullscreen' >/dev/null ||
   ! strings -a "$mac_driver" | grep -Fx 'updateFixedFullscreen' >/dev/null; then
  echo "The Wine Mac driver lacks ForceNativeFullscreen: $mac_driver" >&2
  exit 1
fi

if ! jq -e '.features | index("DedicatedFullscreenRestore") != null' "$embedded_manifest" >/dev/null ||
   ! strings -a "$mac_driver" | grep -Fx 'restoreDedicatedFullscreen' >/dev/null ||
   ! strings -a "$mac_driver" | grep -Fx 'isDedicatedFullscreenWindow:' >/dev/null ||
   ! strings -a "$mac_driver" | grep -Fx 'deferMinimizeForWindow:' >/dev/null; then
  echo "The Wine Mac driver lacks dedicated fullscreen restore support." >&2
  exit 1
fi

if ! jq -e '.features | index("KeepFullscreenVisible") != null' "$embedded_manifest" >/dev/null ||
   ! strings -a "$mac_driver" | grep -Fx 'keepFullscreenWindow:foreground:' >/dev/null; then
  echo "The Wine runtime lacks the dedicated fullscreen minimize check." >&2
  exit 1
fi

# Both the child process dispatcher and the loader must understand the
# named app layout. build.sh adds the actual bundles to its signed copy.
unix_dir="$runtime/lib/wine/x86_64-unix"
if ! jq -e '.features | index("RagnarokDockBundles") != null' "$embedded_manifest" >/dev/null ||
   ! strings -a "$unix_dir/ntdll.so" | grep -Fx '%s/%s.app/Contents/MacOS/%s' >/dev/null ||
   ! strings -a "$unix_dir/wine" | grep -Fx '../../../ntdll.so' >/dev/null; then
  echo "The runtime lacks the Ragnarok app bundle loaders." >&2
  exit 1
fi
# The dispatcher looks up the executable by name. A stale runtime would
# silently fall back to plain Wine even if the new apps were signed correctly.
check_client() {
  local name="$1" role="$2" app="$unix_dir/$1.app" key
  if ! strings -a "$unix_dir/ntdll.so" | grep -Fx "$name" >/dev/null; then
    echo "Wine does not recognize the $name bundle. Rebuild the runtime." >&2
    exit 1
  fi
  [[ -f "$runtime/../../Info.plist" ]] || return 0
  local plist="$app/Contents/Info.plist"
  [[ -s "$app/Contents/Resources/AppIcon.icns" &&
     "$(plutil -extract CFBundleIdentifier raw "$plist")" == "com.rosilicon.wine.$role" ]] || {
    echo "Missing icon or incorrect bundle identifier in $app" >&2
    exit 1
  }
  for key in CFBundleName CFBundleDisplayName CFBundleExecutable; do
    [[ "$(plutil -extract "$key" raw "$plist")" == "$name" ]] || {
      echo "Incorrect $key in $app" >&2
      exit 1
    }
  done
  codesign --verify --strict "$app"
  arch -x86_64 "$app/Contents/MacOS/$name" --version >/dev/null
}
check_client "Patch Client" updater
check_client "Ragnarok Setup" setup
check_client "Ragnarok" game

for arch_dir in i386-windows x86_64-windows; do
  driver="$runtime/lib/wine/$arch_dir/winemac.drv"
  if ! strings -a "$driver" | grep -Fx 'PrivateExtractIconsW' >/dev/null; then
    echo "Missing Ragnarok icon lookup in $driver" >&2
    exit 1
  fi
done

secur32="$runtime/lib/wine/x86_64-unix/secur32.so"
[[ -f "$secur32" ]] || {
  echo "Wine secur32 backend is missing: $secur32" >&2
  exit 1
}

strings -a "$secur32" | grep 'gnutls_global_init' >/dev/null || {
  echo "Wine secur32 was built without GnuTLS; HTTPS will not work." >&2
  exit 1
}

# Wine reaches Vulkan through the Khronos loader, and the loader a driver
# through the manifest the app names in VK_DRIVER_FILES; see assemble.sh.
vulkan_link="$runtime/lib/wine/x86_64-unix/libvulkan.1.dylib"
[[ "$(readlink "$vulkan_link")" == "../../external/libvulkan.1.dylib" && -f "$vulkan_link" ]] || {
  echo "Wine's libvulkan.1.dylib does not lead to the Vulkan loader: $vulkan_link" >&2
  exit 1
}
for icd in kosmickrisp_icd.json moltenvk_icd.json; do
  manifest_path="$runtime/share/vulkan/icd.d/$icd"
  library="$(jq -er '.ICD.library_path' "$manifest_path" 2>/dev/null)" || {
    echo "Vulkan driver manifest is missing or unreadable: $manifest_path" >&2
    exit 1
  }
  [[ -f "$(dirname "$manifest_path")/$library" ]] || {
    echo "Vulkan driver manifest names a missing library: $manifest_path -> $library" >&2
    exit 1
  }
done

# Wine's application menu is titled after the Info.plist embedded in the
# loader (0009-loader-name-the-app-rosilicon.patch): a tree built without it
# shows the game under whatever name its builder chose.
loader="$runtime/lib/wine/x86_64-unix/wine"
strings -a "$loader" | grep -q '<string>com.rosilicon.wine</string>' || {
  echo "The Wine loader is not named ROSilicon: $loader" >&2
  exit 1
}

arch -x86_64 "$runtime/bin/wine" --version >/dev/null

echo "Validated ROSilicon Wine runtime at $runtime"
