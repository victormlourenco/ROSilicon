# Shared by the arm64 runtime scripts: the lock, the folders and the toolchain.
# Sourced, never run.
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "$script_dir/../.." && pwd)"
packaging="$repo_root/Packaging/WineRuntimeArm64"
manifest="$packaging/runtime-lock.json"
cache="${ROSILICON_CACHE:-$HOME/Library/Caches/ROSilicon}"
brew_prefix="${HOMEBREW_PREFIX:-/opt/homebrew}"

# The names Wine gives the module folders of each side.
pe_dir=aarch64-windows
unix_dir=aarch64-unix

step() { printf '==> %s\n' "$*"; }
die() { printf 'error: %s\n' "$*" >&2; exit 1; }
require() { local c; for c in "$@"; do command -v "$c" >/dev/null 2>&1 || die "$c not found"; done; }

require jq
lock() { jq -er "$1" "$manifest"; }

min_macos="$(lock .minimumMacOS)"
export MACOSX_DEPLOYMENT_TARGET="$min_macos"
mingw_version="$(lock .llvmMingw.version)"
mingw="$cache/llvm-mingw-$mingw_version-ucrt-macos-universal"

# Checks <file> against <sha256>.
verify_sha256() {
  local actual
  actual="$(shasum -a 256 "$1" | awk '{print $1}')"
  [[ "$actual" == "$2" ]] || die "checksum mismatch for $1: expected $2, got $actual"
}

# llvm-mingw, in the cache rather than from Homebrew: Homebrew's mingw-w64 is
# GCC, which has no aarch64 target.
fetch_mingw() {
  [[ -x "$mingw/bin/aarch64-w64-mingw32-clang" ]] && return
  step "llvm-mingw $mingw_version"
  mkdir -p "$cache"
  local archive="$cache/${mingw##*/}.tar.xz"
  curl -fL --retry 3 --progress-bar -o "$archive" \
    "https://github.com/$(lock .llvmMingw.repository)/releases/download/$mingw_version/${mingw##*/}.tar.xz"
  verify_sha256 "$archive" "$(lock .llvmMingw.assetSha256)"
  tar -xf "$archive" -C "$cache"
  rm -f "$archive"
}

# Checks <commit> of <repository> out into <folder>; one already there is kept.
fetch_commit() {
  local repository="$1" commit="$2" folder="$3"
  [[ "$(git -C "$folder" rev-parse HEAD 2>/dev/null)" == "$commit" ]] && return
  step "fetching $repository $commit"
  rm -rf "$folder"
  mkdir -p "$folder"
  git -C "$folder" init --quiet
  git -C "$folder" remote add origin "$repository"
  git -C "$folder" fetch --quiet --depth 1 origin "$commit"
  git -C "$folder" -c advice.detachedHead=false checkout --quiet FETCH_HEAD
}
