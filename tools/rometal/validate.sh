#!/usr/bin/env bash
# Check a staged ROMetal before it goes into the app.
#
#     validate.sh --rometal PATH
#
# What can be checked from outside, and what nobody would notice at the right
# moment if it were wrong:
#
#   * The machine each piece is for. A piece built for the wrong one loads
#     nowhere, and the client then has no Direct3D at all.
#   * That d3d9.dll and ddraw.dll export what the client's DirectX 9 and
#     DirectX 7 renderers resolve.
#   * That rometal.dll carries Wine's builtin marker. Without it Wine loads it
#     as a native DLL and never looks for rometal.so, so the bridge has no unix
#     side and Direct3DCreate9 returns NULL.
#   * That rometal.so exports the unix call tables Wine looks up.
set -euo pipefail

usage() {
    echo "Usage: $0 --rometal PATH" >&2
    exit 1
}

rometal=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --rometal)
            [[ $# -ge 2 ]] || usage
            rometal="$2"; shift 2 ;;
        *) usage ;;
    esac
done
[[ -n "$rometal" ]] || usage

[[ -d "$rometal" ]] || {
    echo "No staged ROMetal at $rometal; run 'make rometal'." >&2
    exit 1
}

expected=(
    "d3d9.dll"$'\t'"*PE32 executable*DLL*80386*"
    "ddraw.dll"$'\t'"*PE32 executable*DLL*80386*"
    "wine/i386-windows/rometal.dll"$'\t'"*PE32 executable*DLL*80386*"
    "wine/x86_64-unix/rometal.so"$'\t'"*Mach-O*64-bit*x86_64*"
    "wine/aarch64-unix/rometal.so"$'\t'"*Mach-O*64-bit*arm64*"
)
for entry in "${expected[@]}"; do
    relative="${entry%%$'\t'*}"
    pattern="${entry#*$'\t'}"
    path="$rometal/$relative"
    [[ -f "$path" ]] || { echo "$relative not found: $path" >&2; exit 1; }
    description="$(file -b "$path")"
    # shellcheck disable=SC2053 # the pattern is a glob on purpose
    [[ "$description" == $pattern ]] || {
        echo "$relative is not what it should be:" >&2
        echo "  found:    $description" >&2
        echo "  expected: $pattern" >&2
        exit 1
    }
done

# Exports, read out of the PE export table without a Windows toolchain.
python3 - "$rometal/d3d9.dll" "$rometal/wine/i386-windows/rometal.dll" "$rometal/ddraw.dll" <<'EOF'
import struct, sys

def exports(path):
    data = open(path, "rb").read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    optsize = struct.unpack_from("<H", data, pe + 20)[0]
    opt = pe + 24
    export_rva = struct.unpack_from("<I", data, opt + 96)[0]
    sections = []
    for i in range(nsec):
        s = opt + optsize + i * 40
        vsize, va, rawsize, raw = struct.unpack_from("<IIII", data, s + 8)
        sections.append((va, max(vsize, rawsize), raw))
    def off(rva):
        for va, size, raw in sections:
            if va <= rva < va + size:
                return rva - va + raw
        raise ValueError(hex(rva))
    if not export_rva:
        return set(), data
    e = off(export_rva)
    count, names = struct.unpack_from("<I", data, e + 24)[0], struct.unpack_from("<I", data, e + 32)[0]
    out = set()
    for i in range(count):
        name = off(struct.unpack_from("<I", data, off(names) + 4 * i)[0])
        out.add(data[name:data.index(b"\0", name)].decode())
    return out, data

d3d9, _ = exports(sys.argv[1])
needed = {"Direct3DCreate9", "Direct3DCreate9Ex", "D3DPERF_BeginEvent", "D3DPERF_EndEvent",
          "D3DPERF_GetStatus", "D3DPERF_SetMarker", "Direct3DShaderValidatorCreate9"}
missing = needed - d3d9
if missing:
    sys.exit("d3d9.dll does not export " + ", ".join(sorted(missing)))

bridge, data = exports(sys.argv[2])
if "rometal_call" not in bridge:
    sys.exit("rometal.dll does not export rometal_call")
if data[0x40:0x50] != b"Wine builtin DLL":
    sys.exit("rometal.dll has no Wine builtin marker; run tools/rometal/make-builtin.py on it")
ddraw, _ = exports(sys.argv[3])
needed = {"DirectDrawCreateEx", "DirectDrawCreate", "DirectDrawEnumerateExA", "DirectDrawEnumerateA",
          "DirectDrawCreateClipper"}
missing = needed - ddraw
if missing:
    sys.exit("ddraw.dll does not export " + ", ".join(sorted(missing)))
print("    d3d9.dll exports %d entry points, ddraw.dll %d; rometal.dll is a Wine builtin" % (len(d3d9), len(ddraw)))
EOF

for folder in x86_64-unix aarch64-unix; do
    for symbol in ___wine_unix_call_funcs ___wine_unix_call_wow64_funcs; do
        nm -gU "$rometal/wine/$folder/rometal.so" | grep -q " $symbol\$" || {
            echo "$folder/rometal.so does not export ${symbol#_}" >&2
            exit 1
        }
    done
done
echo "    rometal.so exports both unix call tables"
