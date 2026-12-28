#!/usr/bin/env bash
# Builds the arm64 runtime Packaging/WineRuntimeArm64/runtime-lock.json
# describes, start to finish.
#
#     build-runtime.sh [--output PATH] [--work PATH] [--jobs COUNT] [--profile FILE]
#
# --output defaults to .wine-runtime-arm64 and must not exist. --profile, or
# ROSILICON_WINE_PROFILE, names the provisioning profile to sign with; without
# one the tree is built and checked but macOS will not run it.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"

output="$repo_root/.wine-runtime-arm64" work="$repo_root/.build/wine-runtime-arm64"
profile="${ROSILICON_WINE_PROFILE:-}" jobs=()
while [[ $# -gt 0 ]]; do
  case "$1" in
    --output) output="${2:?}"; shift 2 ;;
    --work) work="${2:?}"; shift 2 ;;
    --profile) profile="${2:?}"; shift 2 ;;
    --jobs) jobs=(--jobs "${2:?}"); shift 2 ;;
    *) die "usage: build-runtime.sh [--output PATH] [--work PATH] [--jobs COUNT] [--profile FILE]" ;;
  esac
done
[[ ! -e "$output" ]] || die "$output already exists; move it aside first"

"$script_dir/build-fex.sh" --work "$work" ${jobs[@]+"${jobs[@]}"}
"$script_dir/build-wine.sh" --work "$work" ${jobs[@]+"${jobs[@]}"}
"$script_dir/assemble.sh" --work "$work" --output "$output"
if [[ -n "$profile" ]]; then
  "$script_dir/sign.sh" --runtime "$output" --profile "$profile"
  "$script_dir/validate.sh" --runtime "$output"
else
  "$script_dir/validate.sh" --runtime "$output" --unsigned
  echo "warning: not signed, so macOS will not run it: tools/wine-runtime-arm64/sign.sh" >&2
fi
