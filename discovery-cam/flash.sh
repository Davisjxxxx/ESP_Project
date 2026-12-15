#!/usr/bin/env bash
# Put the firmware on the device over a USB-C cable.
#
#   ./flash.sh            everything: firmware plus your Wi-Fi details
#   ./flash.sh --wifi     only change the Wi-Fi details or server address
#   ./flash.sh --build    compile from source first (needs ESP-IDF 5.5.4), then flash
set -euo pipefail
cd "$(dirname "$0")"
MODE=${1:-all}
BIN=firmware/prebuilt
PY=backend/.venv/bin/python

case $MODE in all|--wifi|--build) ;; *) sed -n '2,6p' "$0"; exit 1;; esac
[ -x $PY ] || python3 -m venv backend/.venv
$PY -c 'import esptool, esp_idf_nvs_partition_gen' 2>/dev/null || $PY -m pip install -q "esptool>=5" esp-idf-nvs-partition-gen

if [ "$MODE" = --build ]; then
    command -v idf.py >/dev/null || { echo "ESP-IDF is not active. Run:  . ~/esp/esp-idf/export.sh"; exit 1; }
    firmware/fetch_vendor.sh
    (cd firmware && idf.py build)
    mkdir -p $BIN
    cp firmware/build/bootloader/bootloader.bin firmware/build/partition_table/partition-table.bin firmware/build/discovery_cam.bin $BIN/
fi

if [ -z "${PORT:-}" ]; then
    ports=(/dev/ttyACM*)
    [ -e "${ports[0]}" ] || { echo "No device found. Use a data cable, not a charge-only one. If it still does not appear, hold BOOT while plugging it in."; exit 1; }
    [ ${#ports[@]} -eq 1 ] || { echo "More than one device: ${ports[*]}. Pick one:  PORT=/dev/ttyACM0 ./flash.sh"; exit 1; }
    PORT=${ports[0]}
fi
[ -w "$PORT" ] || { echo "No permission to use $PORT. Run this once, then log out and back in:  sudo usermod -aG dialout $USER"; exit 1; }

echo "The device only works on 2.4 GHz Wi-Fi, not 5 GHz."
read -rp "Wi-Fi name: " ssid
read -rsp "Wi-Fi password (hidden): " pass; echo
here=$(tools/my_address.sh --url)
read -rp "Server address [$here]: " server
server=${server:-$here}
key=$(sed -n 's/^DEVICE_KEY=//p' backend/.env 2>/dev/null || true)
[ -n "$key" ] || echo "Note: no device key yet. Run tools/setup.sh on the server, then ./flash.sh --wifi"

tmp=$(mktemp -d); trap 'rm -rf "${tmp:?}"' EXIT
SSID=$ssid PASS=$pass SERVER=$server KEY=$key $PY - "$tmp/nvs.csv" <<'PY'
import csv, os, sys
limits = {"SSID": 31, "PASS": 63, "SERVER": 95, "KEY": 71}
for name, most in limits.items():
    if len(os.environ[name].encode()) > most:
        sys.exit(f"{name} is too long")
if not os.environ["SERVER"].startswith("http://"):
    sys.exit("The server address must start with http://")
with open(sys.argv[1], "w", newline="") as f:
    rows = csv.writer(f)
    rows.writerow(["key", "type", "encoding", "value"])
    rows.writerow(["dc", "namespace", "", ""])
    for key, name in (("ssid", "SSID"), ("pass", "PASS"), ("server", "SERVER"), ("key", "KEY")):
        rows.writerow([key, "data", "string", os.environ[name]])
PY
$PY -m esp_idf_nvs_partition_gen generate "$tmp/nvs.csv" "$tmp/nvs.bin" 0x6000 >/dev/null

files=(0x9000 "$tmp/nvs.bin")
[ "$MODE" = --wifi ] || files+=(0x0 $BIN/bootloader.bin 0x8000 $BIN/partition-table.bin 0x10000 $BIN/discovery_cam.bin)
write_cmd=$($PY -c 'import esptool; print("write-flash" if int(esptool.__version__.split(".")[0]) >= 5 else "write_flash")')
$PY -m esptool --chip esp32s3 --port "$PORT" -b 460800 "$write_cmd" "${files[@]}"
echo "Done. The picture book should appear in a couple of seconds."
