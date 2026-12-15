#!/usr/bin/env bash
# Download Waveshare's board package for the ESP32-S3-Touch-LCD-3.5B, pinned to one tested version.
set -euo pipefail
cd "$(dirname "$0")"
COMMIT=3698bcafe6f6b331e45cd8a0d9d350ccc4e4f749
SRC=examples/factory/components
NEEDED=(esp32_s3_touch_lcd_3_5b esp32-camera XPowersLib sensorlib)

for c in "${NEEDED[@]}"; do [ -d "components/$c" ] || missing=1; done
if [ -z "${missing:-}" ]; then echo "Board package already here."; exit 0; fi

tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT
git init -q "$tmp"
git -C "$tmp" remote add origin https://github.com/waveshareteam/ESP32-S3-Touch-LCD-3.5B.git
git -C "$tmp" sparse-checkout set "${NEEDED[@]/#/$SRC/}"
git -C "$tmp" fetch -q --depth 1 --filter=blob:none origin "$COMMIT"
git -C "$tmp" checkout -q FETCH_HEAD
mkdir -p components
for c in "${NEEDED[@]}"; do rm -rf "components/$c"; cp -r "$tmp/$SRC/$c" components/; done
echo "Board package ready (Waveshare ${COMMIT:0:7})."
