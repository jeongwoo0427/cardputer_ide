# CardputerIDE

A learning platform for controlling embedded hardware in C (and Python) on the M5Stack Cardputer ADV.

- **Firmware**: since 0.9 it owns the whole 8 MB flash (no M5Launcher). Two app slots (OTA), so updates go over Wi-Fi or the USB network; if a new firmware dies within 20 seconds, the device falls back to the previous slot.
- **Web IDE**: `http://cardputer-ide.local/` (over the USB cable: `http://192.168.7.1/`). Explorer for the whole SD card, C (compiled in the browser) and Python apps, vim keys, configurable shortcuts — [web/README.md](web/README.md)
- **Flow**: write in the IDE (or `nvim` + `tools/cide`) → build (`CardputerIDE/apps`) → run and read the log

## Install and update

| When | How |
|---|---|
| First time (or recovery) | Power off → **hold G0 while plugging in USB** (download mode) → [install page](https://jeongwoo0427.github.io/cardputer_ide/) or `tools/install/flash-usb.command` → when done, unplug and switch the power off and on. Saved Wi-Fi (NVS) and the SD card are kept (unless you erase) |
| After that | IDE command "Device: Check for Updates", or `tools/install/update.sh` (POST `/ota`) |

The USB port defaults to **network mode** (CDC-ECM: macOS, Linux, iPadOS, Android), so esptool can't attach. To flash over USB, pick Settings → "Reboot for flashing (USB serial)" on the Cardputer (flash-usb.command asks for this automatically when it can reach the device).

- Plan: [docs/PLAN.md](docs/PLAN.md) · Setup: [docs/SETUP-macos.md](docs/SETUP-macos.md)
- Current: **0.9.28** — brightness scale starts where the panel is still lit (defaults 70 % / dimmed 25 %), WebIDE address editable from the connect chooser too, charging bolt from a sustained plug-in voltage step or a slow rise (5-minute window) and kept across soft reboots, charging bolt within seconds of plugging in (voltage jump), battery level follows a charger too (3-point hysteresis instead of down-only), charging guessed from a rising voltage, FAT buffers sized to the SD card (512 B, not 4 KB), no TLS update check at boot unless the IDE is missing (kept the heap from splitting), idle: dim 1 min, screen off 10 min, sleep 1 h, the same on USB; boot logs free RAM per step, 8 KB more free while a C app runs (one wasm exec env, not two), steadier battery level (slow average; on battery it only goes down, on USB only up), WebAssembly linear memory really comes from the reserved app block (os_mmap wrapped), IDE sign-in survives reboots and updates, a 72 KB block for the running app is reserved at boot (blink failed: heap was split into pieces), Wi-Fi code in flash and fewer Wi-Fi buffers, no Wi-Fi scans while an app runs, every screen in the home screen's colours, Wi-Fi icon for connected / connecting / not connected, 2 s boot logo, WebIDE address editable on the Cardputer, IDE status popover (battery, memory, SD, Wi-Fi), fixed the crash after joining Wi-Fi (update check read the SD card with interrupts off), no Wi-Fi modem power save (crashed right after joining), crash dumps saved to flash (GET /coredump), Network mode (Wi-Fi / Hotspot / Off, hotspot off by default and off after 10 min unused, Wi-Fi radio sleeps when there is nothing to join), WebIDE shows every way in (USB, Wi-Fi, hotspot) and walks through setting one up, screen stays on while a computer is connected over USB, IPv6 link-local so mDNS answers AAAA (name lookups took 5 s), USB network sends queued frames back to back (was dropping them: pages took 10+ s), mDNS name `cardputer-ide.local` (also over the USB cable), backlight PWM at 256 Hz (at 5 kHz the screen stayed dark), screen brightness and automatic dim / off / sleep, IDE settings dialog (all settings and device control), dark / light theme, internet updates, app icon grid, USB network, OTA
