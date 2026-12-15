#!/usr/bin/env bash
# Print this computer's address on the home network, or a placeholder if it has none.
address=$(ip -4 route get 1.1.1.1 2>/dev/null | sed -n 's/.* src \([0-9.]*\).*/\1/p')
[ -n "$address" ] || address=$(hostname -I 2>/dev/null | awk '{print $1}')
address=${address:-CHECK-YOUR-ADDRESS}
if [ "${1:-}" = --url ]; then
    env_file="$(dirname "$0")/../backend/.env"
    port=8000
    if [ -r "$env_file" ]; then
        configured=$(sed -n 's/^DISCOVERY_CAM_PORT=//p' "$env_file")
        port=${configured:-8000}
    fi
    if ! [[ $port =~ ^[1-9][0-9]{0,4}$ ]] || ((port > 65535)); then
        echo "Invalid DISCOVERY_CAM_PORT in backend/.env" >&2
        exit 1
    fi
    echo "http://$address:$port"
else
    echo "$address"
fi
