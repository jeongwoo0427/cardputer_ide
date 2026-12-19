# P5 device results (2026-12-19)

Device: Cardputer ADV, firmware 0.6.0-p5 (`2976ca1`), phone hotspot (2.4 GHz, WPA2)

| Item | Result |
|---|---|
| Scan, password entry and connect with the keyboard | ✅ (the first build hit an interrupt watchdog reset right after connecting → fixed in `2976ca1`) |
| NVS `cide` storage | ✅ `nvs_ok`, kept across reboots |
| Auto connect after reboot | ✅ connect attempt at 3.1 s into boot, IP at 7.7 s (9 s from the reboot command to a response) |
| Scan (`/wifi/scan`) | ✅ about 3 s, duplicate SSIDs merged, sorted by signal |
| Setup page `/` | ✅ opens from the access point side |
| Unknown paths on the access point side | ✅ 404 (redirects only on the hotspot side) |
| Hotspot + QR + captive portal | ⏳ needs checking with a phone. The DNS responder was verified on the host |

## Left over

- Non-ASCII SSIDs show as `?` in the device screen font (ASCII 8x8). Fine on the web page. They can still be picked from the device list.
