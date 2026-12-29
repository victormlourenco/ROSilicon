#!/bin/bash
# Stage and sign real app bundles before the enclosing launcher is signed.
# Run only on build.sh's fresh copy of Wine, never the standalone runtime.
set -euo pipefail
resources="$1"
version="$2"
root="$resources/Wine/lib/wine/x86_64-unix"

bundle() {
    local name="$1" role="$2" icon="$3" app="$root/$1.app"
    local contents="$app/Contents"
    mkdir "$app"
    mkdir -p "$contents/MacOS" "$contents/Resources"
    install -m 755 "$root/wine" "$contents/MacOS/$name"
    # Private builds can supply icons from their own game client. Public
    # releases always have the project's icon available as a fallback.
    if [[ -n "${RO_DOCK_ICONS:-}" ]]; then
        cp "$RO_DOCK_ICONS/$icon.icns" "$contents/Resources/AppIcon.icns"
    else
        cp "$resources/ROSilicon.icns" "$contents/Resources/AppIcon.icns"
    fi
    cat > "$contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0">
<dict>
    <key>CFBundleName</key><string>$name</string>
    <key>CFBundleDisplayName</key><string>$name</string>
    <key>CFBundleExecutable</key><string>$name</string>
    <key>CFBundleIdentifier</key><string>com.rosilicon.wine.$role</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleVersion</key><string>$version</string>
    <key>CFBundleShortVersionString</key><string>$version</string>
    <key>CFBundleIconFile</key><string>AppIcon.icns</string>
    <key>CFBundleAllowMixedLocalizations</key><true/>
    <key>CFBundleDevelopmentRegion</key><string>English</string>
    <key>NSPrincipalClass</key><string>WineApplication</string>
    <key>LSUIElement</key><true/>
</dict>
</plist>
PLIST
    # Ragexe owns the full-screen window in a separate app from the launcher.
    if [[ "$role" == game ]]; then
        plutil -insert LSApplicationCategoryType -string public.app-category.games "$contents/Info.plist"
        plutil -insert LSSupportsGameMode -bool true "$contents/Info.plist"
    fi
    codesign --force --sign - "$app"
    codesign --verify --strict "$app"
}

bundle "Patch Client" updater Ragnarok
bundle "Ragnarok Setup" setup Setup
bundle "Ragnarok" game Ragnarok
