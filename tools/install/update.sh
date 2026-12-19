#!/usr/bin/env bash
# CPX update over the network (Wi-Fi or the USB cable in USB-network mode):
# uploads the web IDE and the new firmware image to the SD card, then you pick
# cpx/cpx_platform.bin -> "Update" in M5Launcher.
#   CPX_HOST=192.168.7.1 ./update.sh     (USB cable)     CPX_PASS=... if a web password is set
set -euo pipefail
cd "$(dirname "$0")"
HOST="${CPX_HOST:-cardputer.local}"
A=(); [[ -n "${CPX_PASS:-}" ]] && A=(-H "X-CPX-Token: $CPX_PASS")
c() { curl -sf -m 300 ${A[@]+"${A[@]}"} "$@"; }
c -m 5 "http://$HOST/info" >/dev/null || { echo "cannot reach http://$HOST (set CPX_HOST=<ip>, or 192.168.7.1 over USB)"; exit 1; }
echo "== web IDE -> SD cpx/www"
for f in www/*.gz; do c -T "$f" "http://$HOST/fs/cpx/www/$(basename "$f")" -o /dev/null && echo "  $(basename "$f")"; done
IMG=$(ls cpx_platform*.bin | grep -v 'a\.bin$' | tail -1)
echo "== $IMG -> SD cpx/cpx_platform.bin"
c -T "$IMG" "http://$HOST/fs/cpx/cpx_platform.bin" -o /dev/null
echo
echo "Last step on the Cardputer: reboot into M5Launcher -> SD -> cpx -> cpx_platform.bin -> Update"
