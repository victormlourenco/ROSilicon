#!/usr/bin/env python3
"""Stamps Wine's builtin marker into a PE DLL.

Wine treats a PE file as one of its own builtins — and so loads the unixlib of
the same name beside it — when the 32 bytes after the DOS header's fixed part
read "Wine builtin DLL". That is all `winebuild --builtin` does, and doing it
here keeps ROMetal buildable without a Wine build tree.
"""
import sys

MARKER = b"Wine builtin DLL"
OFFSET = 0x40


def main(path: str) -> None:
    with open(path, "r+b") as f:
        data = bytearray(f.read())
        if data[:2] != b"MZ":
            sys.exit(f"{path}: not a PE file")
        pe_offset = int.from_bytes(data[0x3C:0x40], "little")
        if pe_offset < OFFSET + 32:
            sys.exit(f"{path}: no room for the builtin marker before the PE header")
        data[OFFSET:OFFSET + 32] = MARKER.ljust(32, b"\0")
        f.seek(0)
        f.write(data)


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("usage: make-builtin.py <dll>")
    main(sys.argv[1])
