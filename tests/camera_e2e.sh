#!/usr/bin/env bash
set -euo pipefail

project_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${1:-$project_dir/build}"
camera="${HWI_QR_TEST_CAMERA:-/dev/video0}"
tmp_root="$project_dir/.tmp"
mkdir -p "$tmp_root"
test_dir="$(mktemp -d "$tmp_root/camera-e2e.XXXXXX")"
feed_pid=""

cleanup() {
    if [[ -n "$feed_pid" ]]; then
        kill "$feed_pid" 2>/dev/null || true
        wait "$feed_pid" 2>/dev/null || true
    fi
    rm -rf -- "$test_dir"
}
trap cleanup EXIT

[[ -c "$camera" ]] || { echo "Camera $camera does not exist" >&2; exit 1; }
[[ -x "$build_dir/hwi-qr" ]] || { echo "Build hwi-qr first" >&2; exit 1; }
[[ -x "$build_dir/hwi-qr-camera-fixture" ]] || { echo "Build hwi-qr-camera-fixture first" >&2; exit 1; }

mkdir -m 700 "$test_dir/runtime" "$test_dir/config"
"$build_dir/hwi-qr-camera-fixture" "$test_dir/account.pgm"

ffmpeg -hide_banner -loglevel error -re -loop 1 -framerate 15 \
    -i "$test_dir/account.pgm" -vf 'scale=640:480:force_original_aspect_ratio=decrease,pad=640:480:(ow-iw)/2:(oh-ih)/2:white,format=yuyv422' \
    -f v4l2 "$camera" &
feed_pid="$!"

for _ in {1..50}; do
    if v4l2-ctl -d "$camera" --all 2>&1 | grep -q 'Video Capture'; then break; fi
    sleep 0.1
done

output="$(env XDG_CONFIG_HOME="$test_dir/config" XDG_RUNTIME_DIR="$test_dir/runtime" \
    HWI_QR_CAMERA_ID="$camera" QT_MEDIA_BACKEND=ffmpeg timeout 20s "$build_dir/hwi-qr" enumerate)"
if [[ "$output" != *'"fingerprint":"deadbeef"'* ]]; then
    echo "Unexpected enumerate result: $output" >&2
    exit 1
fi
printf '%s\n' "$output"
