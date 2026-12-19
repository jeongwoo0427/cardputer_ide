# P5 device test — network

P5 goal: set up Wi-Fi with the device keyboard alone, no SD card file, and have the Cardputer start its own hotspot when there is no access point.

- Scan for access points → pick → type the password on the keyboard → connect
- Networks that worked are stored on the device (NVS `cide` namespace), up to 5, most recently used first
- At boot it joins the saved network with the strongest signal
- If nothing can be joined, the hotspot `CardputerIDE-xxxx` starts by itself (can be turned off in Settings)
- QR for joining the hotspot, QR for the page address
- Joining the hotspot opens the setup page automatically (captive portal). Wi-Fi can be set up from a browser too

## Install

Write over the `cide` partition the Launcher made (nothing outside it is touched). Close Chrome's web flasher tab first — while open it holds the port.

```sh
cd ~/development/cpx-flasher
P=/dev/cu.usbmodem1101
esptool -p $P read-flash 0x8000 0xC00 /tmp/pt.bin
# (old M5Launcher way, not used since 0.9) find the app partition address, then
esptool -p $P -b 921600 write-flash <app partition address> cardputer_ide_p5.bin
```

## 1. Importing an existing wifi.txt

If the SD card has `CardputerIDE/wifi.txt`, the first boot moves it into NVS and renames the file to `wifi.txt.imported`. Delete that file if you don't want the password left in plain text. Without the file, skip this step.

## 2. Connecting with the keyboard

1. Menu **Wi-Fi → Scan & join**
2. Pick the access point (`*` saved, `o` no password, `####` signal)
3. Type the password → Enter

| Key | Action |
|---|---|
| normal keys, Shift | type characters (`;` `.` `` ` `` are typed as characters too) |
| Backspace | delete one character |
| Tab | show / hide the password |
| Enter | connect |
| Esc (fn+`) or G0 | cancel |

Expected: `connected`, the IP, `http://cardputer-ide.local`, `saved on this device`.

- Try a wrong password on purpose → `failed: wrong password`, then it asks whether to type it again
- Hidden networks not in the list: `[ hidden network ]` at the bottom

## 3. Auto connect after a reboot

Settings → Reboot. Success when the bottom line of the home screen shows `wifi 192.168.x.x` (usually within 5 seconds).

## 4. Saved networks

Wi-Fi → Saved networks → pick one → Connect now / Forget. Forget also deletes the password.

## 5. Hotspot and QR

1. WebUI → `Hotspot: OFF (turn on)` → the QR screen appears right away
2. Scan the left QR (1 join wifi) with a phone camera → joins `CardputerIDE-xxxx`
3. The setup page should open by itself. If not, use the right QR (2 open page) or `http://192.168.4.1`
4. On the page: Scan → pick the access point → password → Connect. The moment it connects, the hotspot channel may change and the phone may drop and rejoin briefly.

The hotspot password is generated randomly once and saved, so the QR stays the same.

## 6. Auto hotspot

Forget every saved network, or power on where there is no access point, and after a few seconds the bottom line of the home screen changes to `hotspot CardputerIDE-xxxx`. Once it joins an access point again (and no device is on the hotspot), the hotspot turns off by itself. Turn this off with Settings → `Auto hotspot`.

## Troubleshooting

| Symptom | Check |
|---|---|
| Wi-Fi → Status shows `storage: NOT SAVED` | NVS can't be opened. Works for this boot only. Share the `NVS unavailable (...)` line from the serial log |
| `security not supported` | 5 GHz only or WPA3 only. Use 2.4 GHz WPA2 |
| The setup page doesn't open by itself | tap the phone's "no internet" notice, or type `http://192.168.4.1` |

## What to share

1. A photo of the success screen from step 2
2. Whether it reconnected after the reboot
3. Whether the setup page opened by itself on the hotspot (phone model)
