#!/usr/bin/env bash
# Back up the whole 8MB flash of the Cardputer ADV (Launcher + everything).
#
# 1. Hold G0 while plugging the USB-C cable in (download mode).
# 2. Run: tools/backup.sh            (port auto-detected)
#    or:  tools/backup.sh /dev/cu.usbmodem1101
# 3. Unplug and replug to leave download mode.
#
# Restore (only if something goes wrong):
#   esptool.py --chip esp32s3 -p <PORT> -b 921600 write_flash 0 backups/<file>.bin
set -euo pipefail

if ! command -v esptool.py >/dev/null 2>&1; then
    echo "esptool.py not found. Run '. \$HOME/esp/esp-idf/export.sh' (get_idf) first." >&2
    exit 1
fi

PORT="${1:-}"
if [[ -z "$PORT" ]]; then
    PORT="$(ls /dev/cu.usbmodem* 2>/dev/null | head -n1 || true)"
fi
if [[ -z "$PORT" ]]; then
    echo "No /dev/cu.usbmodem* port. Is the Cardputer plugged in (holding G0)?" >&2
    exit 1
fi

cd "$(dirname "$0")/.."
mkdir -p backups
OUT="backups/cardputer-adv-$(date +%Y%m%d-%H%M%S).bin"

echo "Reading 8MB flash from $PORT -> $OUT (about 2 minutes)"
esptool.py --chip esp32s3 -p "$PORT" -b 921600 read_flash 0 0x800000 "$OUT"

SIZE=$(stat -f%z "$OUT" 2>/dev/null || stat -c%s "$OUT")
if [[ "$SIZE" -ne 8388608 ]]; then
    echo "WARNING: backup size is $SIZE bytes, expected 8388608" >&2
    exit 1
fi
shasum -a 256 "$OUT" | tee "$OUT.sha256"
echo "Done. Keep this file safe (it is ignored by git)."
