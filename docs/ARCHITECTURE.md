# Architecture

CardputerIDE is firmware for the M5Stack **Cardputer ADV** (ESP32-S3FN8, 8 MB flash, no PSRAM) together with a web IDE that the Cardputer serves itself. Apps are written in C or Python in a browser and run on the device.

## Overview

```
Browser (computer or tablet)                     Cardputer ADV
┌──────────────────────────────┐   HTTP     ┌──────────────────────────────────┐
│ Web IDE (from SD card)       │ ─────────▶ │ pf_net: HTTP server, files, OTA  │
│  editor, file explorer       │  Wi-Fi /   │ pf_runner: one app at a time     │
│  C → WebAssembly (xcc)       │  hotspot / │   ├─ pf_wasm   (WAMR)   .wasm    │
│  live check (xcc, MicroPython│  USB cable │   ├─ pf_python (MicroPython) .py │
│  compiled to WASI)           │            │   └─ pf_loader (ELF)    .elf     │
└──────────────────────────────┘            │ pf_appapi: hardware for apps     │
                                            │ device UI: Apps, WebIDE, Files … │
                                            └──────────────────────────────────┘
```

- **C** is compiled to WebAssembly in the browser by [xcc](https://github.com/tyfkda/xcc) (a small C compiler that itself runs as WebAssembly). The device runs it with [WAMR](https://github.com/bytecodealliance/wasm-micro-runtime) in interpreter mode. A faulty app cannot crash the firmware: memory accesses are bounds-checked.
- **Python** runs on the device with MicroPython (embed port, compiled into the firmware). No build step on the device side; the IDE checks syntax with the same MicroPython compiled to WASI.
- **Native ELF** apps (ESP-IDF projects built with `tools/cide`) are supported for code that needs full speed or direct register pointers.

## App runtimes

| Runtime | File on the SD card | Built by | Hardware access |
|---|---|---|---|
| C (WebAssembly) | `apps/<app>.wasm` | web IDE (any browser), `tools/wasmcc` | ESP-IDF-named functions implemented by the firmware (`sdk/c/include`) |
| Python | `apps/<app>.py` (bundled) | web IDE | `machine`, `framebuf`, `lcd`, `cardputer`, `time`, `random` … (`sdk/python/*.pyi`) |
| C (native ELF) | `apps/<app>.elf` | ESP-IDF + `tools/cide` | symbols exported by `pf_loader` |

The Python REPL (`pf_python_repl`) runs in the same app runner under the name `python-repl`. Lines come in through a message buffer (Apps → Python on the device, `POST /repl/line` from the WebIDE); the transcript is app output in the log ring, so both show the same session. Between statements `pf_appapi_repl_pause()` gives the keyboard and the screen back to the terminal; pins, PWM and I2C stay as the last statement left them.

App API (C and Python share `components/pf_appapi`):

| Area | C | Python |
|---|---|---|
| GPIO | `driver/gpio.h` | `machine.Pin` |
| PWM | `driver/ledc.h` | `machine.PWM` |
| ADC | `esp_adc/adc_oneshot.h`, `adc_cali_scheme.h` | `machine.ADC` |
| I2C | `driver/i2c_master.h` | `machine.I2C` |
| Display | `esp_lcd_panel_ops.h`, `bsp/esp-bsp.h` | `lcd`, `framebuf` |
| Keyboard | `bsp_keyboard_read()`, or the TCA8418 over I2C | `cardputer.read_key()`, or `machine.I2C` |
| Audio | `esp_codec_dev.h` | `machine.I2S` |
| Motion sensor | BMI270 over I2C after `bsp_imu_init()` | `machine.I2C` after `cardputer.imu_init()` |
| Time | `vTaskDelay`, `esp_timer_get_time` | `time` |
| Registers | `REG_READ` / `REG_WRITE` (peripheral window only) | `reg` |
| Files | WASI `stdio` under `/sdcard` (`pf_wasm_fs.c`) | `open`, `os` (VfsPosix on `/sdcard`) |
| HTTP / HTTPS | `esp_http_client.h` (`pf_wasm_net.c`) | `requests` |
| LED strips, IR | `led_strip.h`, `ir_remote.h` (`pf_wasm_parts.c`, RMT) | `neopixel`, `ir` |
| Servos, Grove sensors | `iot_servo.h`, `sht3x.h`, `bmp280.h` (header only) | `servo`, `sht3x`, `bmp280` (`sdk/python/lib`, bundled by the IDE) |

Rules the firmware enforces:

- One app runs at a time. Everything an app takes (display, backlight, PWM channels, I2C devices, keyboard, audio) is released when it ends.
- **Esc** or **G0** on the Cardputer always stops the running app, also one that reads the keyboard or the keyboard chip itself. The IDE's Stop button does the same.
- GPIO 19, 20 and 26-32 (USB, flash) are refused.

## Hardware map (Cardputer ADV)

| Function | Part | Connection |
|---|---|---|
| LCD 240×135 | ST7789V2 | SPI: MOSI G35, SCK G36, CS G37, DC G34, RST G33, backlight G38 |
| Internal I2C | — | SDA G8, SCL G9 |
| Keyboard | TCA8418 | I2C 0x34, INT G11 |
| Audio codec | ES8311 | I2C 0x18, I2S SCLK G41, LRCK G43, DSDIN G42, ASDOUT G46 |
| Motion sensor | BMI270 | I2C 0x69 |
| IR transmitter | IR LED | G44 |
| microSD | — | SPI: CLK G40, MOSI G14, MISO G39, CS G12 |
| Battery voltage | 1:2 divider | G10 (ADC1) |
| G0 button | — | GPIO0 |
| Grove | — | G1, G2, 5 V, GND |
| 14-pin header | — | G3, G4, G5, G6, G8, G9, G13, G14, G15, G39, G40, 5VIN, 5VOUT, GND (no 3.3 V) |

Signals are 3.3 V. The header's SPI pins are shared with the SD card and its I2C pins with the internal bus.

## Flash and SD card

Flash (`firmware/partitions.csv`): NVS (at M5Launcher's offset, so saved Wi-Fi survived the switch; not shared with anything at run time), two 3.5 MB app slots for over-the-air updates (a new image that fails within 20 seconds rolls back), and a core dump partition.

Where settings go:

- **The Cardputer's own settings** (Wi-Fi networks, web password, display, volume, power, time zone, host name, USB, auto start): NVS, namespace `cide`, so they work without a card. `settings_backup.c` copies them (not the web password) to `CardputerIDE/device-settings.txt` and puts them back when NVS is empty. NVS that can't be read (`ESP_ERR_NVS_NO_FREE_PAGES` / `NEW_VERSION_FOUND`, e.g. left by another firmware) is erased at boot (`settings_nvs_start`), so the copy comes back and settings are kept again; the UI says so once.
- **Apps' settings** (apps order and pins, Clock, Logger, Messenger, Remote): the SD card, `CardputerIDE/config/<app>.txt`, `key = value` lines (`app_cfg.c`). Versions before 0.24 kept them in NVS; they are moved to the card once.
- **What you make** (apps, projects, recordings, logs, sounds): the SD card.

SD card, `CardputerIDE/`:

| Path | Contents |
|---|---|
| `www/` | the web IDE (gzipped files) |
| `src/`, `src/tutorials/` | app sources (an app is any folder with an `app.json`; new ones go here) |
| `apps/` | installed apps (`.wasm`, `.py`, `.elf`, `.icon`, `.json` with the name): the Apps screen |
| `.run/` | the app started with Run (not installed) |
| `ide/settings.json` | IDE settings and key bindings |
| `logs/`, `recordings/` | files written by the Tools |
| `calc/` | Calculator history, variables and last values |
| `remotes/` | Remote: one file a remote, its learned buttons |
| `config/` | apps' settings, one `<app>.txt` each |
| `music/` | MP3 and WAV files for the Music app |
| `device-settings.txt` | a copy of the Cardputer's own settings (NVS) |

## Sound

One volume for everything (`pf_board/pf_volume.c`): 0-100 in steps of 10, 0 = muted, NVS `vol` (and `vol_last`, the level to return to). It maps onto the top 45 dB of the ES8311 DAC volume register (0x32, 0.5 dB a step), so the steps sound even. `pf_kbd` takes Fn+[ / Fn+] before anything else (apps in key mode too), changes the level and queues `PF_KEY_NOTICE`; whichever UI loop reads keys next draws the level in the title bar for 1.5 s (never over an app that owns the display). Whoever has the speaker open (`ui_tools.c`, `pf_appapi.c`) registers with `pf_volume_listen` and writes the register again. An app's `speaker_volume()` / `esp_codec_dev_set_out_vol()` is a share of the level; `bsp_audio_volume()` / `cardputer.volume()` read it. The Clock timer opens the speaker as an alarm: muted, it rings at the level from before.

Brightness works the same way with Opt+[ / Opt+] (`pf_power_bright_step`, 10 % steps, saved with the other display settings), shown with a sun in the title bar. In Keyboard Mode (`pf_kbd_keyboard_mode`) Opt+[ ] goes to the computer as Cmd/Win+[ ] instead.

Music (`ui_music.c`) plays MP3 and WAV only while it is open. `music_dec.c` turns a file into 16-bit stereo (minimp3 in `components/minimp3`, CC0, MP3 only, built -O2; WAV PCM 8/16-bit), skipping ID3 tags; an MP3's length and seek points come from its average bitrate. Opening a file reads headers only (`mp3_probe`), since the UI task has 8 KB of stack; a task on core 1 with a 24 KB stack (minimp3 keeps ~16.6 KB of scratch on the stack) does all the decoding and writes to I2S with 12 DMA buffers of 480 frames (130 ms at 44.1 kHz, 23 KB) to ride out SD reads, at priority 8; `i` in the player shows decoding load, the slowest read and I2S underruns (`on_send_q_ovf`). Speaker channels run with `auto_clear`, so running dry is silence, not the last buffers again; the UI only reads its position and a level history.

## Network

- **Wi-Fi**: joins a saved network (credentials in NVS, namespace `cide`).
- **Hotspot**: `CardputerIDE-xxxx` with a per-device password, captive portal at `192.168.4.1`. Turns itself off after 10 minutes with nobody connected.
- **USB cable**: always a USB network (ECM, the Cardputer is `192.168.7.1`) plus the USB drive. Settings → Reboot to USB serial makes it a serial port until the next restart (esptool, logs); Keyboard Mode makes it a USB keyboard while its screen is open.
- The web server runs only while the WebIDE screen is open on the Cardputer. Address: `http://cardputer-ide.local/` (mDNS) or the IP. An optional web password protects it.
- **Messenger** uses ESP-NOW broadcasts on the current channel (`pf_net_radio_hold` keeps the radio on and stops the channel-hopping searches while it runs). Packets: `main/msg_proto.h`; voice is IMA ADPCM at 8 kHz, 50 ms a packet, each packet decodable on its own. Broadcasts are not encrypted.
- Updates: the device checks `https://jeongwoo0427.github.io/cardputer_ide/latest/manifest.json`.

## Memory

The ESP32-S3 has about 340 KB of internal RAM and no PSRAM. The firmware keeps what it holds permanently small:

- A 72 KB block is reserved at boot for the running app (WebAssembly linear memory or the Python heap), so it never fails because the heap got split into pieces.
- The app runner thread (16 KB stack) exists only while an app runs.
- The Wi-Fi driver is unloaded while Network is Off; Bluetooth runs only inside its tools.
- Code that doesn't have to run with the flash cache off lives in flash.
- Settings > System monitor shows free memory, the largest free block and each task's stack use (`GET /tasks` gives the same as JSON).

## Source layout

```
firmware/                 ESP-IDF project (v5.5)
  main/                   device UI: home, Apps, WebIDE, Files, Network, Tools, Settings
  components/
    pf_board/             pins, buses, power and idle handling, battery
    pf_ui/                LCD drawing, fonts, screen mirror for the WebIDE's Screen view
    pf_kbd/               keyboard (TCA8418), G0 button, keys injected from the WebIDE
    pf_synth/             synthesizer and note player (plain C): the Synth app and the apps' synth API
    pf_log/               log ring buffer (shown in the IDE)
    pf_net/               Wi-Fi, hotspot, mDNS, HTTP API, file API, sign-in
    pf_usb/               USB network (ECM), USB drive (MSC), USB keyboard (HID, Keyboard Mode)
    pf_update/            over-the-air updates
    pf_runner/            app task, stop, cleanup
    pf_appapi/            hardware layer shared by the C and Python runtimes
    pf_wasm/              WAMR and the ESP-IDF-named natives
    pf_python/            MicroPython (embed port) and its device modules
    pf_loader/            native ELF apps
web/                      web IDE (CodeMirror 6, esbuild), tutorials
sdk/c/include/            headers for C apps (ESP-IDF shape)
sdk/python/               stubs that describe the device's Python modules
tools/                    release, install, flashing and build helpers
apps/                     example apps and the ELF app template
tests/wasm-host/          host tests of the WebAssembly runtime
```

## References

- Cardputer-Adv: https://docs.m5stack.com/en/core/Cardputer-Adv
- ESP-IDF Programming Guide, ESP32-S3 Technical Reference Manual
- xcc: https://github.com/tyfkda/xcc
- WAMR: https://components.espressif.com/components/espressif/wasm-micro-runtime
- MicroPython embed port: https://github.com/micropython/micropython/tree/master/ports/embed
- elf_loader: https://components.espressif.com/components/espressif/elf_loader
