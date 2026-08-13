#!/usr/bin/env bash
set -euo pipefail

project_dir=$(CDPATH= cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=${1:-"$project_dir/build"}
appdir=${HWI_QR_APPDIR:-"$project_dir/HwiQr.AppDir"}

if ! command -v linuxdeploy >/dev/null 2>&1; then
    echo "linuxdeploy is required and was not found in PATH" >&2
    exit 1
fi
if [[ ! -x "$build_dir/hwi-qr" ]]; then
    echo "Build hwi-qr first; $build_dir/hwi-qr does not exist" >&2
    exit 1
fi
if [[ -e "$appdir" ]]; then
    echo "Refusing to overwrite existing AppDir: $appdir" >&2
    echo "Move it aside or set HWI_QR_APPDIR to a fresh path." >&2
    exit 1
fi

cmake --install "$build_dir" --prefix "$appdir/usr"
install -Dm755 "$project_dir/packaging/AppRun" "$appdir/AppRun"
install -Dm644 "$project_dir/packaging/hwi-qr.desktop" "$appdir/hwi-qr.desktop"
install -Dm644 "$project_dir/packaging/hwi-qr.svg" "$appdir/hwi-qr.svg"
install -Dm644 "$project_dir/packaging/hwi-qr.desktop" \
    "$appdir/usr/share/applications/hwi-qr.desktop"
install -Dm644 "$project_dir/packaging/hwi-qr.svg" \
    "$appdir/usr/share/icons/hicolor/scalable/apps/hwi-qr.svg"

export ARCH=${ARCH:-"$(uname -m)"}
case "$ARCH" in
    x86_64|aarch64) ;;
    *) echo "Unsupported AppImage architecture: $ARCH" >&2; exit 1 ;;
esac

linuxdeploy \
    --appdir "$appdir" \
    --desktop-file "$project_dir/packaging/hwi-qr.desktop" \
    --icon-file "$project_dir/packaging/hwi-qr.svg" \
    --output appimage
