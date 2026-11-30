#!/usr/bin/env bash
# Run ROMetal's pixel test (Renderer/test/ffptest.cpp) under the Wine runtime.
#
#     run-test.sh                  build ffptest.exe and run it
#     run-test.sh --prefix PATH    use (and keep) this Wine prefix
#     run-test.sh --ex             through Direct3DCreate9Ex, as Ragexe does
#
# The test is a 32-bit D3D9 client of its own — never the game, which is not
# to be started from scripts — drawing what Ragnarok draws and checking the
# pixels it reads back. It runs in a throwaway prefix, against the staged
# .rometal and the .wine-runtime tree, the same way the launcher would run
# the client: d3d9.dll native, rometal.dll found through WINEDLLPATH.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
RUNTIME="${WINE_RUNTIME:-$ROOT/.wine-runtime}"
ROMETAL="${ROMETAL:-$ROOT/.rometal}"
PREFIX=""
TEST_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        --prefix)
            [[ $# -ge 2 ]] || { echo "error: --prefix needs a path" >&2; exit 1; }
            PREFIX="$2"; shift 2 ;;
        --ex) TEST_ARGS=(ex); shift ;;
        *) echo "usage: $(basename "$0") [--prefix PATH] [--ex]" >&2; exit 1 ;;
    esac
done

[[ -x "$RUNTIME/bin/wine" ]] || { echo "error: no Wine runtime at $RUNTIME (make runtime)" >&2; exit 1; }
[[ -f "$ROMETAL/d3d9.dll" ]] || { echo "error: no staged ROMetal at $ROMETAL (make rometal)" >&2; exit 1; }

WORK="$ROOT/.rometal-build/test"
mkdir -p "$WORK"
i686-w64-mingw32-g++ -std=c++17 -O1 -o "$WORK/ffptest.exe" "$ROOT/Renderer/test/ffptest.cpp" \
    -static -static-libgcc -static-libstdc++ -ld3d9 -lgdi32 -luser32
cp "$ROMETAL/d3d9.dll" "$WORK/d3d9.dll"

if [[ -z "$PREFIX" ]]; then
    PREFIX="$WORK/prefix"
fi
export WINEPREFIX="$PREFIX"
export WINEDEBUG="${WINEDEBUG:--all}"
export WINEDLLOVERRIDES="d3d9=n,b"
export WINEDLLPATH="$ROMETAL/wine"
export DYLD_LIBRARY_PATH="$RUNTIME/lib/external${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
export PATH="$RUNTIME/bin:$PATH"
export ROMETAL_LOG="${ROMETAL_LOG:-2}"

if [[ ! -d "$PREFIX/drive_c" ]]; then
    echo "==> creating a test prefix in $PREFIX"
    "$RUNTIME/bin/wine" wineboot --init >/dev/null 2>&1
fi

# Wine finds a builtin by name only when the system folder has a file for it;
# the launcher links this one on every ROMetal launch, and so does this.
ln -sf "$ROMETAL/wine/i386-windows/rometal.dll" "$WINEPREFIX/drive_c/windows/syswow64/rometal.dll"

echo "==> ffptest.exe"
cd "$WORK"
set +e
"$RUNTIME/bin/wine" ffptest.exe "${TEST_ARGS[@]+"${TEST_ARGS[@]}"}"
status=$?
set -e
"$RUNTIME/bin/wineserver" -w 2>/dev/null || true
exit "$status"
