#!/usr/bin/env bash
# Build a self-contained AppImage bundling the build host's Qt libraries.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
BUILD_DIR="${BUILD_DIR:-$ROOT/build-release}"
DIST_DIR="${DIST_DIR:-$ROOT/dist}"
WORK_DIR="$ROOT/build-appimage"
TOOLS_DIR="${APPIMAGE_TOOLS_DIR:-$WORK_DIR/tools}"
ARCH="$(uname -m)"

if [ "$ARCH" != "x86_64" ]; then
    echo "error: AppImage build currently supports x86_64 only (got $ARCH)" >&2
    exit 1
fi

BIN="$BUILD_DIR/paipai-ai-assistant"
if [ ! -x "$BIN" ]; then
    echo "==> Building release binary ($VERSION)"
    cmake -S "$ROOT" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release >/dev/null
    cmake --build "$BUILD_DIR" -j >/dev/null
fi

mkdir -p "$TOOLS_DIR" "$DIST_DIR"

download_tool() {
    local name="$1"
    local url="$2"
    if [ ! -x "$TOOLS_DIR/$name" ]; then
        echo "==> Downloading $name"
        curl -fL --retry 3 --connect-timeout 30 -o "$TOOLS_DIR/$name.part" "$url"
        mv "$TOOLS_DIR/$name.part" "$TOOLS_DIR/$name"
        chmod +x "$TOOLS_DIR/$name"
    fi
}

download_tool "linuxdeploy-x86_64.AppImage" \
    "https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage"
download_tool "linuxdeploy-plugin-qt-x86_64.AppImage" \
    "https://github.com/linuxdeploy/linuxdeploy-plugin-qt/releases/download/continuous/linuxdeploy-plugin-qt-x86_64.AppImage"

QMAKE_BIN="${QMAKE:-}"
if [ -z "$QMAKE_BIN" ]; then
    QMAKE_BIN="$(command -v qmake6 || command -v qmake || true)"
fi
if [ -z "$QMAKE_BIN" ] || [ ! -x "$QMAKE_BIN" ]; then
    echo "error: qmake6/qmake not found; install qmake6 or set QMAKE" >&2
    exit 1
fi
export QMAKE="$QMAKE_BIN"
# linuxdeploy locates its plugin through PATH or next to its own executable.
export PATH="$TOOLS_DIR:$PATH"

# AppImage tools are AppImages themselves; extract-and-run works without FUSE.
export APPIMAGE_EXTRACT_AND_RUN=1
export EXTRA_QT_MODULES="svg;"
export EXTRA_PLATFORM_PLUGINS="libqoffscreen.so;libqwayland-egl.so;libqwayland-generic.so"
export LINUXDEPLOY_OUTPUT_VERSION="$VERSION"
export LDAI_NO_APPSTREAM=1

APPDIR="$WORK_DIR/AppDir"
rm -rf "$APPDIR"
mkdir -p "$APPDIR/apprun-hooks"
cat > "$APPDIR/apprun-hooks/paipai-isolate-qt.sh" <<'HOOK'
# Force Qt to use only the plugins bundled inside the AppImage.
_ada_appdir="${APPDIR:-$this_dir}"
export QT_PLUGIN_PATH="$_ada_appdir/usr/plugins"
export QT_QPA_PLATFORM_PLUGIN_PATH="$_ada_appdir/usr/plugins/platforms"
unset _ada_appdir
HOOK

# Qt6Network links against GSSAPI/Kerberos, which in turn needs libcom_err.
# linuxdeploy's excludelist leaves libcom_err to the host, but minimal systems
# (including the Debian 13 smoke image) may not have it installed. Bundle it
# explicitly so the AppImage stays self-contained.
LIBCOM_ERR="$(ldconfig -p 2>/dev/null | awk '$1 == "libcom_err.so.2" { print $NF; exit }')"
if [ -z "$LIBCOM_ERR" ]; then
    LIBCOM_ERR="$(find /lib /usr/lib /lib64 /usr/lib64 -name 'libcom_err.so.2' -print -quit 2>/dev/null || true)"
fi
if [ -z "$LIBCOM_ERR" ] || [ ! -e "$LIBCOM_ERR" ]; then
    echo "error: libcom_err.so.2 not found on build host" >&2
    exit 1
fi
mkdir -p "$APPDIR/usr/lib"
cp -L "$LIBCOM_ERR" "$APPDIR/usr/lib/libcom_err.so.2"

APPIMAGE_NAME="paipai-ai-assistant-${VERSION}-${ARCH}.AppImage"
rm -f "$DIST_DIR/$APPIMAGE_NAME"

echo "==> Building AppImage ($VERSION)"
(
    cd "$DIST_DIR"
    LDAI_OUTPUT="$APPIMAGE_NAME" "$TOOLS_DIR/linuxdeploy-x86_64.AppImage" \
        --appdir "$APPDIR" \
        --executable "$BIN" \
        --desktop-file "$ROOT/packaging/paipai-ai-assistant.desktop" \
        --icon-file "$ROOT/packaging/paipai-ai-assistant.png" \
        --plugin qt \
        --output appimage
)

if [ ! -f "$DIST_DIR/$APPIMAGE_NAME" ]; then
    echo "error: expected AppImage not found: $DIST_DIR/$APPIMAGE_NAME" >&2
    ls -la "$DIST_DIR" >&2 || true
    exit 1
fi

require_bundled() {
    local pattern="$1"
    if ! find "$APPDIR" -name "$pattern" | grep -q .; then
        echo "error: AppImage AppDir is missing required file: $pattern" >&2
        exit 1
    fi
}
require_bundled 'libQt6Core.so.6*'
require_bundled 'libQt6Svg.so.6*'
require_bundled 'libcom_err.so.2*'
require_bundled 'libqsvg.so'
require_bundled 'libqxcb.so'
require_bundled 'libqoffscreen.so'
require_bundled 'libqwayland-egl.so'
require_bundled 'libqwayland-generic.so'

( cd "$DIST_DIR" && sha256sum paipai-ai-assistant* > SHA256SUMS )

echo "==> AppImage: $DIST_DIR/$APPIMAGE_NAME"
ls -lh "$DIST_DIR/$APPIMAGE_NAME"
