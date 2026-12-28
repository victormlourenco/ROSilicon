#!/usr/bin/env bash
# Run the Ragnarok-shaped benchmark (Renderer/test/upbench.cpp) on ROMetal,
# under the Wine runtime.
#
#     run-bench.sh [frames] [sprites] [uploads]
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
RUNTIME="${WINE_RUNTIME:-$ROOT/.wine-runtime-arm64}"
ROMETAL="${ROMETAL:-$ROOT/.rometal}"
FRAMES="${1:-600}"
SPRITES="${2:-3000}"
MODE="${3:-}" # "uploads": mid-frame texture updates, as the client does

WORK="$ROOT/.rometal-build/bench"
mkdir -p "$WORK"
i686-w64-mingw32-g++ -std=c++17 -O2 -o "$WORK/upbench.exe" "$ROOT/Renderer/test/upbench.cpp" \
    -static -static-libgcc -static-libstdc++ -ld3d9 -lgdi32 -luser32
cp "$ROMETAL/d3d9.dll" "$WORK/d3d9.dll"

export WINEPREFIX="${WINEPREFIX:-$ROOT/.rometal-build/test/prefix-arm64}"
export WINEDEBUG=-all
export WINEDLLOVERRIDES="d3d9=n,b"
export PATH="$RUNTIME/bin:$PATH"
[[ -d "$WINEPREFIX/drive_c" ]] || "$RUNTIME/bin/wine" wineboot --init >/dev/null 2>&1

# Wine finds a builtin by name only when the system folder has a file for it;
# the launcher links this one on every ROMetal launch, and so does this.
ln -sf "$ROMETAL/wine/i386-windows/rometal.dll" "$WINEPREFIX/drive_c/windows/syswow64/rometal.dll"

echo "==> ROMetal"
(cd "$WORK" && WINEDLLPATH="$ROMETAL/wine" "$RUNTIME/bin/wine" upbench.exe "$FRAMES" "$SPRITES" $MODE 2>&1 \
    | grep -v '^rometal:')
"$RUNTIME/bin/wineserver" -w 2>/dev/null || true
