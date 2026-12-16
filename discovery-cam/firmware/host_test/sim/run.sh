#!/usr/bin/env bash
# Run the whole device on a PC against the real server.  Usage: run.sh BUILD_DIR PHOTO.jpg [mash seconds]
# Needs: backend installed (tools/setup.sh) and the quest audio built.
set -euo pipefail
BUILD=$(realpath "$1"); PHOTO=$(realpath "$2"); MASH=${3:-300}
REPO=$(cd "$(dirname "$0")/../../.." && pwd)
PY=${PYTHON:-$REPO/backend/.venv/bin/python}
WORK=$BUILD/sim_work
cmake -E rm -rf "$WORK" "$BUILD/sdcard"; mkdir -p "$WORK" "$BUILD/sdcard"
echo target > "$WORK/see"
"$PY" "$REPO/firmware/host_test/sim/make_photos.py" "$PHOTO" "$WORK"
[ -d "${CLIPS:-}" ] && cp -r "$CLIPS" "$BUILD/sdcard/clips"
pids=()
trap 'kill "${pids[@]}" 2>/dev/null || true' EXIT
"$PY" "$REPO/firmware/host_test/sim/fake_ollama.py" 18434 "$WORK/see" & pids+=($!)
(cd "$REPO/backend" && DEVICE_KEY=secret OLLAMA_URL=http://127.0.0.1:18434 \
    exec "$PY" -m uvicorn app.main:app --port 18000 --log-level warning) & pids+=($!)
for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/18000) 2>/dev/null && break; sleep 0.2; done
SIM_SERVER=http://127.0.0.1:18000 "$BUILD/test_flow" "$REPO/firmware/main/assets.bin" "$WORK" "$MASH" 2> "$WORK/device.log" \
    || { tail -40 "$WORK/device.log"; exit 1; }
