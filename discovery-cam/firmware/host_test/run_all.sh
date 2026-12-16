#!/usr/bin/env bash
# Every check that does not need the device. Needs: tools/setup.sh done, cmake, a C compiler, libjpeg-dev.
#   firmware/host_test/run_all.sh PHOTO.jpg          any 640x480 JPEG
set -euo pipefail
PHOTO=$(realpath "${1:?usage: run_all.sh PHOTO.jpg}")
cd "$(dirname "$0")/../.."
export PYTHON=${PYTHON:-$PWD/backend/.venv/bin/python}
BUILD=${BUILD:-/tmp/discovery-cam-tests}
mkdir -p "$BUILD"
[ -d "$BUILD/lvgl" ] || git clone -q --depth 1 -b v9.6.0 https://github.com/lvgl/lvgl.git "$BUILD/lvgl"
[ -d "$BUILD/cjson" ] || git clone -q --depth 1 -b v1.7.19 https://github.com/DaveGamble/cJSON.git "$BUILD/cjson"

(cd backend && "$PYTHON" -m pytest -q)
"$PYTHON" firmware/host_test/sim/make_photos.py "$PHOTO" "$BUILD"
"$PYTHON" -c "import sys; from PIL import Image; open(sys.argv[2],'wb').write(Image.open(sys.argv[1]).convert('RGB').resize((640,480)).tobytes())" "$PHOTO" "$BUILD/photo.rgb"
for kind in address,undefined thread; do
    out=$BUILD/${kind%%,*}
    cmake -S firmware/host_test -B "$out" -DSANITIZE=$kind -DLVGL_DIR="$BUILD/lvgl" -DCJSON_DIR="$BUILD/cjson" > /dev/null
    cmake --build "$out" -j"$(nproc)" > "$out.log" 2>&1 || { tail -30 "$out.log"; exit 1; }
    if [ $kind != thread ]; then
        mkdir -p "$out/screens" && "$out/test_core" && "$out/ui_shots" firmware/main/assets.bin "$BUILD/photo.rgb" "$out/screens" 2>/dev/null
        cmake -E rm -rf "$out/card" && "$PYTHON" firmware/host_test/sim/make_test_card.py "$out/card"
        "$out/test_card" firmware/main/assets.bin "$BUILD/full.jpg" 2>/dev/null
    fi
    for fault in "" SIM_NO_SPEAKER=1 SIM_SLOW_CAMERA=1 SIM_BUSY_SCENE=1 SIM_NO_MOTION=1; do
        echo "-- whole device, $kind ${fault:-(no faults)}"
        env $fault firmware/host_test/sim/run.sh "$out" "$PHOTO" 60
        ! grep -q "WARNING: ThreadSanitizer" "$out/sim_work/device.log" || { echo "race conditions found, see $out/sim_work/device.log"; exit 1; }
    done
done
echo "All checks passed."
