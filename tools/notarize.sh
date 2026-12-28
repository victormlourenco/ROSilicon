#!/usr/bin/env bash
# Has Apple notarize an app or a disk image, and staples the ticket to it so it
# opens on a Mac that is offline too.
#
#     notarize.sh --keychain-profile NAME PATH.app|PATH.dmg
#
# The credentials live in the keychain, never here. Store them once, in
# Terminal, with an app-specific password from account.apple.com:
#
#     xcrun notarytool store-credentials NAME --apple-id EMAIL --team-id TEAM
#
# This uploads PATH to Apple. What Apple rejects is printed, file by file.
set -euo pipefail

die() { printf 'error: %s\n' "$*" >&2; exit 1; }
profile="" target=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    --keychain-profile) profile="${2:?}"; shift 2 ;;
    -*) die "usage: notarize.sh --keychain-profile NAME PATH" ;;
    *) target="$1"; shift ;;
  esac
done
[[ -n "$profile" && -n "$target" ]] || die "usage: notarize.sh --keychain-profile NAME PATH"
[[ -e "$target" ]] || die "nothing at $target"
command -v jq >/dev/null || die "jq not found: brew install jq"

# Told apart here, before an upload Apple would turn down minutes later.
signature="$(codesign -dvv "$target" 2>&1)" || die "$target is not signed"
grep -q '^Authority=Developer ID Application' <<< "$signature" \
  || die "$target is not signed with a Developer ID; set CODESIGN_IDENTITY"
codesign --verify --strict "$target" || die "the signature of $target does not verify"

work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
case "$target" in
  *.app) upload="$work/$(basename "$target" .app).zip"
         ditto -c -k --keepParent "$target" "$upload" ;;
  *.dmg) upload="$target" ;;
  *) die "neither an .app nor a .dmg: $target" ;;
esac

echo "==> notarizing $(basename "$target") (Apple usually takes a few minutes)"
xcrun notarytool submit "$upload" --keychain-profile "$profile" --wait \
  --output-format json > "$work/result.json" 2> "$work/errors" || true
id="$(jq -r '.id // empty' "$work/result.json" 2>/dev/null || true)"
status="$(jq -r '.status // empty' "$work/result.json" 2>/dev/null || true)"
if [[ "$status" != Accepted ]]; then
  cat "$work/errors" "$work/result.json" >&2
  if [[ -n "$id" ]]; then
    xcrun notarytool log "$id" --keychain-profile "$profile" "$work/log.json" >/dev/null 2>&1 || true
    [[ ! -f "$work/log.json" ]] \
      || jq -r '.statusSummary, (.issues // [] | .[] | "  \(.severity): \(.path): \(.message)")' "$work/log.json" >&2
  fi
  die "Apple did not notarize $target (status: ${status:-none}${id:+, submission $id})"
fi

xcrun stapler staple -q "$target" || die "could not staple the ticket to $target"
xcrun stapler validate -q "$target" || die "the ticket stapled to $target does not validate"
# Gatekeeper's own verdict, the one a downloaded copy will get.
case "$target" in
  *.app) spctl --assess --type execute "$target" ;;
  *.dmg) spctl --assess --type open --context context:primary-signature "$target" ;;
esac || die "Gatekeeper still refuses $target"
echo "==> notarized $target"
