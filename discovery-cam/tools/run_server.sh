#!/usr/bin/env bash
# Start the home server. Leave this window open while playing quests.
set -euo pipefail
cd "$(dirname "$0")/../backend"
curl -fs http://127.0.0.1:11434/api/version >/dev/null || { echo "Ollama is not running. Start it with:  ollama serve"; exit 1; }
url=$(../tools/my_address.sh --url)
echo "Device address: $url"
exec .venv/bin/python -m uvicorn app.main:app --host 0.0.0.0 --port "${url##*:}"
