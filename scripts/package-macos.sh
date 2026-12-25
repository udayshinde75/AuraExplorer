#!/usr/bin/env bash
# Builds AURA.app with Qt inside, signs it for this Mac and puts it into dist/AURA.dmg.
# Set CODESIGN_IDENTITY to a "Developer ID Application" identity to sign for other Macs (then notarize it).
set -euo pipefail
cd "$(dirname "$0")/.."
[[ "$(uname -s)" == Darwin ]] || { echo "This script needs macOS." >&2; exit 1; }

qt="${QT_PREFIX:-$(brew --prefix qt)}"
deploy="$(command -v macdeployqt || true)"
[[ -n "$deploy" ]] || deploy="$qt/bin/macdeployqt"
identity="${CODESIGN_IDENTITY:--}"

cmake --preset macos-release -DAURA_BUILD_TESTS=OFF -DCMAKE_PREFIX_PATH="$qt" -B build/package
cmake --build build/package
rm -rf dist
cmake --install build/package --prefix "$PWD/dist"

app=dist/AURA.app
"$deploy" "$app" -always-overwrite -verbose=1
[[ -d "$app/Contents/Frameworks/QtWebEngineCore.framework/Helpers/QtWebEngineProcess.app" ||
    -d "$app/Contents/Frameworks/QtWebEngineCore.framework/Versions/A/Helpers/QtWebEngineProcess.app" ]] ||
    { echo "QtWebEngineProcess is missing from the bundle." >&2; exit 1; }

# From the inside out. The web engine's helper runs JavaScript, so it needs the JIT entitlement.
helper="$(find "$app/Contents/Frameworks" -name QtWebEngineProcess.app -type d -not -path '*/Current/*' | head -1)"
options=(--force --timestamp=none --sign "$identity")
[[ "$identity" != "-" ]] && options=(--force --timestamp --options runtime --sign "$identity")
find "$app/Contents" \( -name '*.dylib' -o -name '*.so' \) -type f -exec codesign "${options[@]}" {} \;
codesign "${options[@]}" --entitlements resources/macos/webengine.entitlements "$helper"
find "$app/Contents/Frameworks" -maxdepth 1 -name '*.framework' -exec codesign "${options[@]}" {} \;
codesign "${options[@]}" --entitlements resources/macos/webengine.entitlements "$app"
codesign --verify --deep --strict "$app"

if grep -q /opt/homebrew <<<"$(otool -L "$app/Contents/MacOS/AURA")"; then
    echo "The app still links to Homebrew libraries." >&2
    exit 1
fi
lipo -archs "$app/Contents/MacOS/AURA"
hdiutil create -volname AURA -srcfolder "$app" -ov -format UDZO dist/AURA.dmg
echo "Packaged: dist/AURA.dmg"
echo "On the target Mac, run once: AURA.app/Contents/Resources/setup.sh --app"
