#!/usr/bin/env bash
# Check a built x87sidecar before it goes into a release.
set -euo pipefail
[[ $# -eq 2 && "$1" == "--sidecar" ]] || { echo "usage: $(basename "$0") --sidecar PATH" >&2; exit 1; }
sidecar="$2"
fail() { echo "error: $sidecar $1" >&2; exit 1; }

[[ -x "$sidecar" ]] || fail "is missing or not executable"
[[ "$(file -b "$sidecar")" == *"Mach-O 64-bit executable arm64"* ]] || fail "is not an arm64 executable"
codesign --verify "$sidecar" 2>/dev/null || fail "is not validly signed"
# Without the patch the client of 2026-12-22 hangs at startup, see
# docs/x87-translation.md. Read whole: grep -q would close the pipe on strings.
strings -a "$sidecar" | grep 'X87_JIT_HOT_PAGES: installed\|X87_JIT_HOT_PAGES: %s' >/dev/null \
    || fail "was built without the hot-pages patch"
echo "Validated x87sidecar at $sidecar"
