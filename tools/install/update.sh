#!/usr/bin/env bash
# CPX update over the network (Wi-Fi, or the USB cable in USB-network mode):
# uploads the web IDE to the SD card, then installs the firmware over the air
# (POST /ota). The Cardputer restarts; a bad image rolls back by itself.
#   CPX_HOST=192.168.7.1 ./update.sh     (USB cable)     CPX_PASS=... if a web password is set
set -euo pipefail
cd "$(dirname "$0")"
HOST="${CPX_HOST:-cardputer.local}"
A=(); [[ -n "${CPX_PASS:-}" ]] && A=(-H "X-CPX-Token: $CPX_PASS")
c() { curl -sf -m 300 ${A[@]+"${A[@]}"} "$@"; }
c -m 5 "http://$HOST/info" >/dev/null || { echo "cannot reach http://$HOST (set CPX_HOST=<ip>, or 192.168.7.1 over USB)"; exit 1; }
echo "== web IDE -> SD cpx/www"
for f in www/*.gz; do c -T "$f" "http://$HOST/fs/cpx/www/$(basename "$f")" -o /dev/null && echo "  $(basename "$f")"; done
IMG=$(ls cpx_platform*.bin | tail -1)
echo "== firmware $IMG -> OTA"
c -X POST --data-binary @"$IMG" -H 'Content-Type: application/octet-stream' "http://$HOST/ota"
echo "== waiting for the restart"
for i in $(seq 1 40); do sleep 2; c -m 2 "http://$HOST/info" && { echo; exit 0; }; done
echo "no answer yet: check the Cardputer screen"
