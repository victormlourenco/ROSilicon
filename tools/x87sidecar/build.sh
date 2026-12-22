#!/usr/bin/env bash
# Build the x87sidecar the app ships, from the pinned upstream tag with our
# patches on top.
#
# Packaging/X87Sidecar/source-lock.json names the repository, tag, commit and
# patches. The result lands in .x87sidecar, which is gitignored, and build.sh
# copies it into the app from there in preference to the checked-in upstream
# release in Resources/x87sidecar, which has none of the patches.
#
#     build.sh                 build into .x87sidecar
#     build.sh --output PATH   write the binary to PATH instead
#     build.sh --src PATH      reuse a checkout, taken as already patched
#     build.sh --install       install CMake and Ninja with Homebrew first
#     build.sh --test          also test the hot-pages patch on this Mac's Rosetta
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
LOCK="$ROOT/Packaging/X87Sidecar/source-lock.json"
OUTPUT="$ROOT/.x87sidecar/x87sidecar"
SRC=""
TEST=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --output)
            [[ $# -ge 2 ]] || { echo "error: --output needs a path" >&2; exit 1; }
            OUTPUT="$2"; shift 2 ;;
        --src)
            [[ $# -ge 2 ]] || { echo "error: --src needs a path" >&2; exit 1; }
            SRC="$2"; shift 2 ;;
        --install) brew install cmake ninja; shift ;;
        --test) TEST=1; shift ;;
        *) echo "usage: $(basename "$0") [--output PATH] [--src PATH] [--install] [--test]" >&2; exit 1 ;;
    esac
done

for tool in git cmake ninja python3 xcrun; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: $tool not found — run 'make x87sidecar-toolchain'" >&2
        exit 1
    }
done

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

if [[ -z "$SRC" ]]; then
    read -r REPO TAG COMMIT < <(python3 -c '
import json, sys
lock = json.load(open(sys.argv[1]))
print(lock["repository"], lock["tag"], lock["commit"])
' "$LOCK")
    SRC="$WORK/src"
    echo "==> cloning $REPO ($TAG)"
    git -c advice.detachedHead=false clone --quiet --depth 1 --branch "$TAG" "$REPO" "$SRC"
    actual="$(git -C "$SRC" rev-parse HEAD)"
    [[ "$actual" == "$COMMIT" ]] || {
        echo "error: $TAG is $actual, not the locked $COMMIT" >&2
        exit 1
    }
    while IFS= read -r patch; do
        echo "==> applying $(basename "$patch")"
        git -C "$SRC" apply "$ROOT/Packaging/X87Sidecar/$patch"
    done < <(python3 -c '
import json, sys
print("\n".join(json.load(open(sys.argv[1]))["patches"]))
' "$LOCK")
fi

echo "==> building (release)"
log="$WORK/build.log"
targets=(x87sidecar)
[[ "$TEST" == 0 ]] || targets+=(test_hot_pages test_jit_hot_page_x86_64)
{ cmake -S "$SRC" -B "$WORK/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    && cmake --build "$WORK/build" --target "${targets[@]}"; } >"$log" 2>&1 \
    || { cat "$log" >&2; exit 1; }

if [[ "$TEST" == 1 ]]; then
    bin="$WORK/build/bin"
    echo "==> testing on macOS $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
    # Where the patch goes in this Rosetta, then whether it does its job.
    "$bin/test_hot_pages"
    "$bin/x87sidecar" --cooperative "$bin/tests/test_jit_hot_page" 20000
    X87_JIT_HOT_PAGES=1 "$bin/x87sidecar" --cooperative "$bin/tests/test_jit_hot_page" 5000000 fast
fi

# x87sidecar, not x87sidecar_entitled: Wine hands it the task port, so it needs
# no entitlements. install replaces the file rather than writing into it, which
# matters when a running game still has the old one mapped.
mkdir -p "$(dirname "$OUTPUT")"
install -m 0755 "$WORK/build/bin/x87sidecar" "$OUTPUT"
echo "==> $OUTPUT"
