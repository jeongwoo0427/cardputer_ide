#!/usr/bin/env bash
# CardputerIDE update over the network (Wi-Fi, or the USB cable in USB-network mode):
# uploads the web IDE to the SD card, then installs the firmware over the air
# (POST /ota). The Cardputer restarts; a bad image rolls back by itself.
#   CIDE_HOST=192.168.7.1 ./update.sh     (USB cable)     CIDE_PASS=... if a web password is set
set -euo pipefail
cd "$(dirname "$0")"
HOST="${CIDE_HOST:-cardputer-ide.local}"
A=(); [[ -n "${CIDE_PASS:-}" ]] && A=(-H "X-CIDE-Token: $CIDE_PASS")
c() { curl -sf -m 300 ${A[@]+"${A[@]}"} "$@"; }
c -m 5 "http://$HOST/info" >/dev/null || { echo "cannot reach http://$HOST (set CIDE_HOST=<ip>, or 192.168.7.1 over USB)"; exit 1; }
echo "== web IDE -> SD CardputerIDE/www"
for f in www/*.gz; do c -T "$f" "http://$HOST/fs/CardputerIDE/www/$(basename "$f")" -o /dev/null && echo "  $(basename "$f")"; done
IMG=$(ls cardputer_ide*.bin | tail -1)
echo "== firmware $IMG -> OTA"
c -X POST --data-binary @"$IMG" -H 'Content-Type: application/octet-stream' "http://$HOST/ota"
echo "== waiting for the restart"
for i in $(seq 1 40); do sleep 2; c -m 2 "http://$HOST/info" && { echo; exit 0; }; done
echo "no answer yet: check the Cardputer screen"
