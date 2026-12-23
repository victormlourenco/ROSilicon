#!/usr/bin/env bash
# Tests 0012-ntdll-leave-hot-rosetta-pages-writable.patch against the Rosetta of
# this Mac, without building Wine: rosetta.c is taken out of the patch and
# compiled into a small x86_64 program.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
patch="$here/../../../Packaging/WineRuntime/patches/0012-ntdll-leave-hot-rosetta-pages-writable.patch"
work="$(mktemp -d "${TMPDIR:-/tmp}/rosilicon-hot-pages.XXXXXX")"
trap 'rm -rf "$work"' EXIT

git -C "$work" init -q
git -C "$work" apply --include=dlls/ntdll/unix/rosetta.c "$patch"
mv "$work/dlls/ntdll/unix/rosetta.c" "$work/rosetta.c"

echo "==> the injected code is hot_pages.s"
python3 "$here/gen.py" > "$work/blob"
python3 - "$work/blob" "$work/rosetta.c" <<'PY'
import sys
blob, source = (open(p).read() for p in sys.argv[1:])
sys.exit(None if blob in source else "rosetta.c does not hold what gen.py prints")
PY

# The little of Wine's headers that rosetta.c needs.
mkdir "$work/wine"
touch "$work/config.h" "$work/ntstatus.h"
cat > "$work/unix_private.h" <<'H'
#include <stdio.h>
typedef int BOOL;
#define TRUE 1
#define FALSE 0
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define max(a, b) ((a) > (b) ? (a) : (b))
H
cat > "$work/wine/debug.h" <<'H'
#define WINE_DEFAULT_DEBUG_CHANNEL(x)
#define ERR(...) fprintf(stderr, "err: " __VA_ARGS__)
#define TRACE(...) fprintf(stderr, "trace: " __VA_ARGS__)
H
clang -arch x86_64 -O2 -Wall -Werror -I"$work" -o "$work/test" "$here/test_hot_page.c" "$work/rosetta.c"

echo "==> testing on macOS $(sw_vers -productVersion) ($(sw_vers -buildVersion))"
X87_JIT_HOT_PAGES=0 "$work/test" 20000
"$work/test" 5000000 fast
ROSETTA_DISABLE_AOT=1 "$work/test" 5000000 fast
X87_JIT_HOT_PAGES=100 "$work/test" 1000000 fast
for ((i = 0; i < 50; i++)); do "$work/test" 200000 >/dev/null 2>&1 || { echo "run $i failed" >&2; exit 1; }; done
echo "==> 50 more runs passed"
