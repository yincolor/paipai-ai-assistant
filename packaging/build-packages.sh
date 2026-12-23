#!/usr/bin/env bash
# Build release binary and package it as .tar.gz, .deb and .rpm.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
RELEASE="${RELEASE:-1}"
BUILD_DIR="${BUILD_DIR:-$ROOT/build-release}"
DIST_DIR="${DIST_DIR:-$ROOT/dist}"

DEB_ARCH="$(dpkg --print-architecture 2>/dev/null || echo amd64)"
case "$DEB_ARCH" in
  amd64)  RPM_ARCH="x86_64" ;;
  arm64)  RPM_ARCH="aarch64" ;;
  armhf)  RPM_ARCH="armv7hl" ;;
  i386)   RPM_ARCH="i686" ;;
  *)      RPM_ARCH="$DEB_ARCH" ;;
esac

echo "==> Building release binary ($VERSION)"
cmake -S "$ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$BUILD_DIR" -j >/dev/null

STAGE_ROOT="$(mktemp -d)"
trap 'rm -rf "$STAGE_ROOT"' EXIT
STAGE="$STAGE_ROOT/stage"
mkdir -p "$STAGE/DEBIAN" \
         "$STAGE/usr/bin" \
         "$STAGE/usr/share/applications" \
         "$STAGE/usr/share/icons/hicolor/512x512/apps" \
         "$STAGE/usr/share/doc/paipai-ai-assistant"
for sz in 16 24 32 48 64 128 256; do
    mkdir -p "$STAGE/usr/share/icons/hicolor/${sz}x${sz}/apps"
done

BIN="$BUILD_DIR/paipai-ai-assistant"
[ -x "$BIN" ] || { echo "binary not found: $BIN" >&2; exit 1; }

install -m 755 "$BIN" "$STAGE/usr/bin/paipai-ai-assistant"
install -m 644 "$ROOT/packaging/paipai-ai-assistant.desktop" \
    "$STAGE/usr/share/applications/paipai-ai-assistant.desktop"
install -m 644 "$ROOT/packaging/paipai-ai-assistant.png" \
    "$STAGE/usr/share/icons/hicolor/512x512/apps/paipai-ai-assistant.png"
for sz in 16 24 32 48 64 128 256; do
    install -m 644 "$ROOT/packaging/icons/${sz}x${sz}/paipai-ai-assistant.png" \
        "$STAGE/usr/share/icons/hicolor/${sz}x${sz}/apps/paipai-ai-assistant.png"
done
install -m 644 "$ROOT/README.md" \
    "$STAGE/usr/share/doc/paipai-ai-assistant/README.md"
install -m 644 "$ROOT/LICENSE" \
    "$STAGE/usr/share/doc/paipai-ai-assistant/LICENSE"

cat > "$STAGE/usr/share/doc/paipai-ai-assistant/copyright" <<'EOF'
Format: https://www.debian.org/doc/packaging-manuals/copyright-format/1.0/
Upstream-Name: paipai-ai-assistant

Files: *
Copyright: 2025 Paipai AI Assistant contributors
License: AGPL-3.0-or-later
 This program is free software: you can redistribute it and/or modify it under
 the terms of the GNU Affero General Public License as published by the Free
 Software Foundation, either version 3 of the License, or (at your option) any
 later version.
 .
 This program is distributed in the hope that it will be useful, but WITHOUT
 ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 FOR A PARTICULAR PURPOSE. See the GNU Affero General Public License for more
 details.
 .
 On Debian systems, the full text of the GNU Affero General Public License
 version 3 can be found in /usr/share/common-licenses/AGPL-3.
EOF

INSTALLED_SIZE="$(du -sk "$STAGE/usr" | awk '{print $1}')"

cat > "$STAGE/DEBIAN/control" <<EOF
Package: paipai-ai-assistant
Version: ${VERSION}-${RELEASE}
Section: utils
Priority: optional
Architecture: ${DEB_ARCH}
Installed-Size: ${INSTALLED_SIZE}
Depends: libc6, libstdc++6, libqt6core6, libqt6gui6, libqt6widgets6, libqt6svg6, qt6-svg-plugins
Maintainer: Paipai AI Assistant <noreply@example.com>
Description: Desktop client for the PI coding agent
 Native Qt6 desktop client that talks to the PI coding agent over its RPC
 JSONL protocol. Supports streaming chat, virtualized message list, tool call
 display, attachments, plugin management, multi-session tabs and persistence.
EOF

mkdir -p "$DIST_DIR"
rm -f "$DIST_DIR"/paipai-ai-assistant* "$DIST_DIR"/SHA256SUMS

echo "==> Building .tar.gz"
TGZ_NAME="paipai-ai-assistant-${VERSION}-linux-${RPM_ARCH}"
TGZ_DIR="$STAGE_ROOT/tgz/$TGZ_NAME"
mkdir -p "$TGZ_DIR"
cp -a "$STAGE/usr" "$TGZ_DIR/usr"
cp "$ROOT/README.md" "$ROOT/LICENSE" "$TGZ_DIR/"
tar -czf "$DIST_DIR/${TGZ_NAME}.tar.gz" -C "$STAGE_ROOT/tgz" "$TGZ_NAME"

echo "==> Building .deb"
DEB_FILE="$DIST_DIR/paipai-ai-assistant_${VERSION}-${RELEASE}_${DEB_ARCH}.deb"
if ! command -v dpkg-deb >/dev/null 2>&1; then
    echo "error: dpkg-deb not found; cannot build .deb" >&2
    exit 1
fi
dpkg-deb --root-owner-group --build "$STAGE" "$DEB_FILE" >/dev/null

echo "==> Building .rpm"
RPM_FILE="$DIST_DIR/paipai-ai-assistant-${VERSION}-${RELEASE}.${RPM_ARCH}.rpm"
python3 "$ROOT/packaging/build_rpm.py" \
    --root "$STAGE" \
    --version "$VERSION" \
    --release "$RELEASE" \
    --arch "$RPM_ARCH" \
    --out "$RPM_FILE"

( cd "$DIST_DIR" && sha256sum paipai-ai-assistant* > SHA256SUMS )

echo "==> Packages in $DIST_DIR"
ls -lh "$DIST_DIR"
