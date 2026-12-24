#!/usr/bin/env bash
set -euo pipefail

VERSION="${1:-0.5.0}"
ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
APPDIR="$ROOT_DIR/dist/OpenStreamControl.AppDir"

rm -rf "$APPDIR"
mkdir -p "$APPDIR/usr/bin/ui" "$APPDIR/usr/bin/store" "$APPDIR/usr/share/applications" "$APPDIR/usr/share/udev/rules.d"

cp "$ROOT_DIR/build/OpenStreamControl" "$APPDIR/usr/bin/OpenStreamControl"
cp "$ROOT_DIR/apps/desktop/ui/index.html" "$APPDIR/usr/bin/ui/index.html"
cp -r "$ROOT_DIR/store/"* "$APPDIR/usr/bin/store/"
cp "$ROOT_DIR/packaging/linux/99-hercules-stream200xlr.rules" "$APPDIR/usr/share/udev/rules.d/"

cat > "$APPDIR/OpenStreamControl.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=OpenStream Control
Comment=Controleur natif pour Hercules Stream 200 XLR
Exec=OpenStreamControl
Icon=openstreamcontrol
Categories=AudioVideo;Audio;Utility;
Terminal=false
EOF
cp "$APPDIR/OpenStreamControl.desktop" "$APPDIR/usr/share/applications/"

cat > "$APPDIR/AppRun" <<'EOF'
#!/usr/bin/env bash
HERE="$(dirname "$(readlink -f "${0}")")"
exec "$HERE/usr/bin/OpenStreamControl" "$@"
EOF
chmod +x "$APPDIR/AppRun" "$APPDIR/usr/bin/OpenStreamControl"

mkdir -p "$ROOT_DIR/dist"
if command -v appimagetool >/dev/null 2>&1; then
  ARCH=x86_64 appimagetool "$APPDIR" "$ROOT_DIR/dist/OpenStreamControl-${VERSION}-x86_64.AppImage"
else
  tar -czf "$ROOT_DIR/dist/OpenStreamControl-${VERSION}-linux-x86_64.tar.gz" -C "$APPDIR/usr/bin" .
fi
echo "[OK] Package Linux v${VERSION} genere dans dist/"
