#!/usr/bin/env bash
# One-time setup of the home server on Linux. Safe to run again.
set -euo pipefail
cd "$(dirname "$0")/../backend"
MODEL=${VISION_MODEL:-qwen3-vl:4b-instruct}
KOKORO=https://github.com/thewh1teagle/kokoro-onnx/releases/download/model-files-v1.0

step() { printf '\n== %s\n' "$1"; }
need() { command -v "$1" >/dev/null || { echo "Missing '$1'. Install it with:  $2"; exit 1; }; }

step "Checking tools"
need python3 "sudo apt install python3 python3-venv"
need ffmpeg "sudo apt install ffmpeg"
need curl "sudo apt install curl"
need ollama "curl -fsSL https://ollama.com/install.sh | sh"

step "Python packages"
[ -x .venv/bin/python ] || python3 -m venv .venv
.venv/bin/pip install -q -r requirements.txt

step "Voice model (about 350 MB, once)"
mkdir -p models
fetch() { [ -s "models/$1" ] || { curl -fL --progress-bar -o "models/$1.part" "$KOKORO/$1" && mv "models/$1.part" "models/$1"; }; }
fetch voices-v1.0.bin
if [ ! -s models/kokoro-timed.onnx ]; then
    fetch kokoro-v1.0.onnx
    .venv/bin/python -m app.tts models/kokoro-v1.0.onnx models/kokoro-timed.part
    mv models/kokoro-timed.part models/kokoro-timed.onnx
fi

step "Vision model: $MODEL (about 3.3 GB, once)"
ollama pull "$MODEL"

step "Device key"
if [ ! -f .env ]; then
    (umask 077; printf 'DEVICE_KEY=%s\nVISION_MODEL=%s\n' "$(python3 -c 'import secrets; print(secrets.token_hex(16))')" "$MODEL" > .env)
    echo "Created backend/.env"
else
    echo "Keeping the existing backend/.env"
fi

step "Recording the 20 quest words (2 to 3 minutes, once)"
.venv/bin/python -m app.lesson

printf '\nDone. Start the server with:  tools/run_server.sh\n'
