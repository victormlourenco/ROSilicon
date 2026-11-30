#!/usr/bin/env bash
# Run the Ragnarok-shaped benchmark (Renderer/test/upbench.cpp) on ROMetal and,
# for comparison, on the DXVK the app ships, both under the Wine runtime.
#
#     run-bench.sh [frames] [sprites] [uploads]
#
# DXVK runs on MoltenVK with MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1, which is
# how the launcher runs it.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
RUNTIME="${WINE_RUNTIME:-$ROOT/.wine-runtime}"
ROMETAL="${ROMETAL:-$ROOT/.rometal}"
DXVK="${DXVK:-$ROOT/.d9vk/d3d9.dll}"
[[ -f "$DXVK" ]] || DXVK="$ROOT/Resources/d9vk/d3d9.dll"
FRAMES="${1:-600}"
SPRITES="${2:-3000}"
MODE="${3:-}" # "uploads": mid-frame texture updates, as the client does

WORK="$ROOT/.rometal-build/bench"
mkdir -p "$WORK/rometal" "$WORK/dxvk"
i686-w64-mingw32-g++ -std=c++17 -O2 -o "$WORK/upbench.exe" "$ROOT/Renderer/test/upbench.cpp" \
    -static -static-libgcc -static-libstdc++ -ld3d9 -lgdi32 -luser32
cp "$WORK/upbench.exe" "$WORK/rometal/"
cp "$WORK/upbench.exe" "$WORK/dxvk/"
cp "$ROMETAL/d3d9.dll" "$WORK/rometal/d3d9.dll"
cp "$DXVK" "$WORK/dxvk/d3d9.dll"

export WINEPREFIX="${WINEPREFIX:-$ROOT/.rometal-build/test/prefix}"
export WINEDEBUG=-all
export WINEDLLOVERRIDES="d3d9=n,b"
export DYLD_LIBRARY_PATH="$RUNTIME/lib/external${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}"
export PATH="$RUNTIME/bin:$PATH"
[[ -d "$WINEPREFIX/drive_c" ]] || "$RUNTIME/bin/wine" wineboot --init >/dev/null 2>&1

# Wine finds a builtin by name only when the system folder has a file for it;
# the launcher links this one on every ROMetal launch, and so does this.
ln -sf "$ROMETAL/wine/i386-windows/rometal.dll" "$WINEPREFIX/drive_c/windows/syswow64/rometal.dll"

echo "==> ROMetal"
(cd "$WORK/rometal" && WINEDLLPATH="$ROMETAL/wine" "$RUNTIME/bin/wine" upbench.exe "$FRAMES" "$SPRITES" $MODE 2>&1 \
    | grep -v -e '^Rosetta' -e '^MachExc' -e '^rometal:')
"$RUNTIME/bin/wineserver" -w 2>/dev/null || true

echo "==> DXVK on MoltenVK ($DXVK)"
(cd "$WORK/dxvk" && VK_DRIVER_FILES="$RUNTIME/share/vulkan/icd.d/moltenvk_icd.json" \
    MVK_CONFIG_SYNCHRONOUS_QUEUE_SUBMITS=1 DXVK_ASYNC=1 DXVK_LOG_LEVEL=none \
    "$RUNTIME/bin/wine" upbench.exe "$FRAMES" "$SPRITES" $MODE 2>&1 | grep -v -e '^Rosetta' -e '^MachExc' -e '^\[mvk-' -e '^\s')
"$RUNTIME/bin/wineserver" -w 2>/dev/null || true
