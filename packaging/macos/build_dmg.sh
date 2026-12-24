#!/usr/bin/env bash
set -euo pipefail

VERSION="${1:-0.5.0}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
APP_BUNDLE="$ROOT_DIR/dist/OpenStreamControl.app"

rm -rf "$APP_BUNDLE"
mkdir -p "$APP_BUNDLE/Contents/MacOS" "$APP_BUNDLE/Contents/Resources/ui" "$APP_BUNDLE/Contents/Resources/store"

cp "$ROOT_DIR/build/OpenStreamControl" "$APP_BUNDLE/Contents/MacOS/OpenStreamControl"
chmod +x "$APP_BUNDLE/Contents/MacOS/OpenStreamControl"
cp "$ROOT_DIR/apps/desktop/ui/index.html" "$APP_BUNDLE/Contents/Resources/ui/index.html"
cp -r "$ROOT_DIR/store/"* "$APP_BUNDLE/Contents/Resources/store/"

cat > "$APP_BUNDLE/Contents/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>CFBundleExecutable</key>
  <string>OpenStreamControl</string>
  <key>CFBundleIdentifier</key>
  <string>com.openstreamcontrol.app</string>
  <key>CFBundleName</key>
  <string>OpenStream Control</string>
  <key>CFBundleVersion</key>
  <string>${VERSION}</string>
  <key>CFBundleShortVersionString</key>
  <string>${VERSION}</string>
  <key>CFBundlePackageType</key>
  <string>APPL</string>
  <key>LSMinimumSystemVersion</key>
  <string>13.0</string>
  <key>NSHighResolutionCapable</key>
  <true/>
</dict>
</plist>
EOF

DMG_OUT="$ROOT_DIR/dist/OpenStreamControl-${VERSION}-macOS.dmg"
rm -f "$DMG_OUT"
hdiutil create -volname "OpenStream Control ${VERSION}" -srcfolder "$APP_BUNDLE" -ov -format UDZO "$DMG_OUT"
echo "[OK] Image macOS generee : $DMG_OUT"
