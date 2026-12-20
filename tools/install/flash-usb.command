#!/bin/bash
# One-time USB flash: CardputerIDE takes over the whole flash (any other firmware is replaced).
# Writes bootloader + partition table + OTA data + firmware. NVS (saved Wi-Fi)
# and the SD card are not touched. Later updates go over the air (update.sh / IDE).
# Double-click in Finder, or run it in a terminal. Output is also saved to flash.log.
cd "$(dirname "$0")"
exec > >(tee flash.log) 2>&1
echo "== CardputerIDE USB flash ($(date))"
ESPTOOL=$(command -v esptool || command -v esptool.py || ls /opt/homebrew/bin/esptool /usr/local/bin/esptool 2>/dev/null | head -1)
[ -n "$ESPTOOL" ] || { echo "esptool not found (brew install esptool)"; read -r -p "Enter to close"; exit 1; }
P=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1)
if [ -z "$P" ]; then
  # USB-network mode: ask the Cardputer (cable or Wi-Fi) to come back as a serial port once
  for h in 192.168.7.1 cardputer-ide.local ${CIDE_HOST:-}; do
    A=(); [ -n "$CIDE_PASS" ] && A=(-H "X-CIDE-Token: $CIDE_PASS")
    if curl -s -m 3 -X POST ${A[@]+"${A[@]}"} "http://$h/reboot?usb=serial" 2>/dev/null | grep -q rebooting; then
      echo "asked $h to reboot with USB serial"; break
    fi
  done
  for i in $(seq 1 20); do P=$(ls /dev/cu.usbmodem* 2>/dev/null | head -1); [ -n "$P" ] && break; sleep 1; done
fi
[ -n "$P" ] || { echo "no Cardputer serial port. On the Cardputer: Settings > Reboot for flashing (USB serial), then run this again"; read -r -t 120 -p "Enter to close"; exit 1; }
if lsof "$P" >/dev/null 2>&1; then echo "port busy:"; lsof "$P"; read -r -p "close that program, then Enter to close"; exit 1; fi
echo "port $P"
"$ESPTOOL" --chip esp32s3 -p "$P" -b 921600 --before default-reset --after hard-reset write-flash \
  --flash-mode dio --flash-freq 80m --flash-size 8MB \
  0x0 bootloader.bin 0x8000 partition-table.bin 0xe000 ota_data_initial.bin 0x10000 cardputer_ide.bin
rc=$?
echo "esptool exit $rc"
if [ $rc -eq 0 ]; then
  echo "== waiting for the Cardputer on Wi-Fi"
  for i in $(seq 1 45); do
    for h in 192.168.7.1 cardputer-ide.local ${CIDE_HOST:-}; do
      if v=$(curl -s -m 2 "http://$h/info") && echo "$v" | grep -q '"version"'; then
        echo "$v"
        echo "== web IDE -> SD CardputerIDE/www ($h)"
        for f in www/*.gz; do curl -sf -m 120 -T "$f" "http://$h/fs/CardputerIDE/www/$(basename "$f")" -o /dev/null && echo "  $(basename "$f")"; done
        echo "DONE"; sleep 3; exit 0
      fi
    done
    sleep 2
  done
  echo "flashed, but not on Wi-Fi yet (check the screen)"
fi
read -r -t 60 -p "Enter to close"
