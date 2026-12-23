#!/usr/bin/env python3
"""Assemble hot_pages.s and print the tables rosetta.c holds."""
import pathlib, struct, subprocess, tempfile
here = pathlib.Path(__file__).resolve().parent
with tempfile.TemporaryDirectory() as t:
    o = f"{t}/o.o"
    subprocess.run(["clang", "-arch", "arm64", "-c", here / "hot_pages.s", "-o", o], check=True)
    d = open(o, "rb").read()
secs, p = {}, 32
for _ in range(struct.unpack_from("<I", d, 16)[0]):
    cmd, size = struct.unpack_from("<II", d, p)
    if cmd == 0x19:
        for i in range(struct.unpack_from("<I", d, p + 64)[0]):
            q = p + 72 + 80 * i
            name = d[q:q + 16].rstrip(b"\0").decode()
            _, sz, off, _, _, nrel = struct.unpack_from("<QQIIII", d, q + 32)
            assert nrel == 0, f"{name} has relocations"
            secs[name] = d[off:off + sz]
    p += size
fault, protect, end = struct.unpack("<QQQ", secs["__data"][-24:])
code = secs["__text"][:end]
words = struct.unpack(f"<{len(code) // 4}I", code)
lines = [", ".join(f"0x{w:08X}" for w in words[i:i + 8]) + "," for i in range(0, len(words), 8)]
print(f"#define FAULT_HOOK   0x{fault:x}\n#define PROTECT_HOOK 0x{protect:x}\n"
      "static const uint32_t blob_code[] =\n{\n    " + "\n    ".join(lines) + "\n};")
