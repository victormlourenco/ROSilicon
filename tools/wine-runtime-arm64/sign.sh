#!/usr/bin/env bash
# Signs an assembled arm64 runtime so that macOS runs it.
#
#     sign.sh --runtime PATH --profile FILE.provisionprofile
#
# Wine's arm64 loader reserves the low 4 GB for 32-bit code, and macOS allows
# that only with com.apple.developer.cross-architecture-support. Apple
# restricts that entitlement: it counts only next to a provisioning profile
# granting it, in a bundle signed by a certificate the profile lists. Ad hoc
# signing cannot carry it, and the loader is killed at launch without it.
#
# The profile decides the rest. A Developer ID one runs on every Mac and can be
# notarized; a development one runs only on the Macs it lists. The certificate
# is whichever one in the keychain the profile names. docs/wine-arm64.md says
# how to get both.
#
# The entitlements follow Mach9's bin/bundle-wine.sh
# (https://github.com/athei/mach9), Copyright (c) Alexander Theißen, zlib license.
. "$(dirname "${BASH_SOURCE[0]}")/lib.sh"

runtime="" profile="${ROSILICON_WINE_PROFILE:-}"
while [[ $# -gt 0 ]]; do
  case "$1" in
    --runtime) runtime="${2:?}"; shift 2 ;;
    --profile) profile="${2:?}"; shift 2 ;;
    *) die "usage: sign.sh --runtime PATH --profile FILE" ;;
  esac
done
[[ -n "$runtime" && -n "$profile" ]] || die "--runtime and --profile are required"
app="$runtime/lib/wine/$unix_dir/wine.app"
[[ -d "$app" ]] || die "no wine.app in $runtime"
[[ -f "$profile" ]] || die "no profile at $profile"

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
buddy=/usr/libexec/PlistBuddy
security cms -D -i "$profile" > "$work/profile.plist" 2>/dev/null || die "$profile is not a signed provisioning profile"
granted() { "$buddy" -c "Print :$1" "$work/profile.plist" 2>/dev/null; }

bundle_id="$(lock .loaderBundleIdentifier)"
[[ "$("$buddy" -c 'Print :CFBundleIdentifier' "$app/Contents/Info.plist")" == "$bundle_id" ]] \
  || die "the loader was not built as $bundle_id"
team="$(granted TeamIdentifier:0)" || die "the profile names no team"
[[ "$(granted Entitlements:com.apple.application-identifier)" == "$team.$bundle_id" ]] \
  || die "the profile is for '$(granted Entitlements:com.apple.application-identifier)', not $team.$bundle_id"
[[ "$(granted Entitlements:com.apple.developer.cross-architecture-support)" == true ]] \
  || die "the profile does not grant com.apple.developer.cross-architecture-support"
expires="$(plutil -extract ExpirationDate raw -o - "$work/profile.plist")"
[[ "$expires" > "$(date -u +%Y-%m-%dT%H:%M:%SZ)" ]] || die "the profile expired on $expires"

# By SHA-1, among the certificates the profile lists: macOS rejects the
# profile beside a signature made with any other.
security find-identity -v -p codesigning | awk '/^ *[0-9]+\)/ {print $2}' > "$work/keychain"
identity="" index=0
while certificate="$(plutil -extract "DeveloperCertificates.$index" raw -o - "$work/profile.plist" 2>/dev/null)"; do
  sha="$(base64 --decode <<< "$certificate" | shasum -a 1 | awk '{print toupper($1)}')"
  if grep -qx "$sha" "$work/keychain"; then identity="$sha"; break; fi
  index=$((index + 1))
done
[[ -n "$identity" ]] || die "none of the profile's certificates is in the keychain with its private key"

if [[ "$(granted ProvisionsAllDevices)" == true ]]; then
  kind="Developer ID"
  timestamp=(--timestamp)
else
  kind="development"
  timestamp=(--timestamp=none)
  echo "    a development profile: this runtime starts only on the Macs it lists"
fi
step "signing as $team with a $kind profile, valid until $expires"

while IFS= read -r -d '' file; do
  [[ "$(file -b "$file")" == Mach-O* ]] || continue
  codesign --force --options runtime "${timestamp[@]}" --sign "$identity" "$file" 2>/dev/null \
    || die "could not sign $file"
done < <(find "$runtime" -path "$app" -prune -o -type f -print0)

cp "$profile" "$app/Contents/embedded.provisionprofile"
# What each is for, besides the two that tie the loader to the profile:
#   custom-x18-abi-toggle               Windows code keeps its TEB in x18
#   cs.allow-jit                        FEX's translated code is MAP_JIT memory
#   cs.disable-executable-page-protection   the client writes to its own code
#   cs.disable-library-validation       rometal.so and lib/external are dlopen()ed
"$buddy" \
  -c "Add :com.apple.application-identifier string $team.$bundle_id" \
  -c "Add :com.apple.developer.team-identifier string $team" \
  -c 'Add :com.apple.developer.cross-architecture-support bool true' \
  -c 'Add :com.apple.security.custom-x18-abi-toggle bool true' \
  -c 'Add :com.apple.security.cs.allow-jit bool true' \
  -c 'Add :com.apple.security.cs.disable-executable-page-protection bool true' \
  -c 'Add :com.apple.security.cs.disable-library-validation bool true' \
  "$work/entitlements.plist" >/dev/null
codesign --force --options runtime "${timestamp[@]}" --sign "$identity" \
  --entitlements "$work/entitlements.plist" "$app"
codesign --verify --strict "$app"
step "signed $runtime"
