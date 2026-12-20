# CardputerIDE plan

> Target: M5Stack **Cardputer ADV** (ESP32-S3FN8, 8 MB flash, no PSRAM)
> Written: 2026-12-19 · Status: **v0.4** (direction changed to WebIDE + web IDE + C/Python apps)

## 1. Goal and usage flow

A learning platform for controlling embedded hardware in C (and Python). Code → build → save → run **from nothing but a browser, on a MacBook, iPad or Android tablet**.

```
Cardputer power on → M5Launcher → CardputerIDE
   ├─ joins a saved Wi-Fi network automatically (or its own hotspot from the menu)
   ├─ the WebIDE server always runs in the background
   └─ device screen: Apps / WebIDE / Files / Network / Tools / Settings (keyboard)

Laptop or tablet browser opens the IP (or cardputer-ide.local) → web IDE
   ├─ new app: pick a language (C or Python)
   ├─ code → [Build] (C compiles inside the browser) → [Save] → SD card CardputerIDE/apps
   └─ [Run] → runs on the device right away, output appears in the IDE console

Saved apps also show up in the device's Apps menu and can be started from the keyboard.
```

### Why this structure (what changed from v0.3)

- **Building on a tablet alone** is a requirement. Putting clang for Xtensa in the browser is heavy (81 MB or more).
- So **C is compiled to WebAssembly in the browser** (xcc, a 349 KB compiler) and the device runs it with **WAMR** (Espressif's official WebAssembly runtime). Experiment results: `docs/notes/spike-wasm-c.md`.
- Headers and function names used by apps match **ESP-IDF exactly** (`driver/gpio.h`, `i2c_master_transmit`, `vTaskDelay`, `REG_WRITE` …). The same source built on a Mac with `cide` also runs as a real ESP-IDF ELF.
- **Python apps** run `.py` files from the SD card directly with the MicroPython built into the platform. No build step.

### Three app runtimes

| Runtime | App file | Made in | Use |
|---|---|---|---|
| **C (WebAssembly)** | `<app>.wasm` | web IDE (any device) | main learning path |
| **Python (MicroPython)** | `<app>.py` | web IDE (any device) | quick experiments, Python practice |
| C (native ELF) | `<app>.elf` | Mac + ESP-IDF + `cide` | when speed or direct register access matters, nvim work |

### How it differs from real-world work (C WebAssembly mode)

- Registers can't be written through pointers → the platform performs `REG_READ/REG_WRITE` (same names and code shape as ESP-IDF).
- Interrupt handlers run inside the platform and apps receive events through a queue (ISR → task hand-off, the standard real-world pattern).
- It's an interpreter, so it is slower than native → µs-level timing is left to peripherals such as RMT, SPI and LEDC.
- In return, **a crashing app never takes the platform down** (memory bounds checks).

## 2. Hardware

### 2.1 Built-in parts (Cardputer ADV)

| Function | Part | Connection |
|---|---|---|
| LCD 240×135 | ST7789V2 | SPI: MOSI G35, SCK G36, CS G37, DC G34, RST G33, BL G38 |
| Internal I2C bus | — | SDA G8, SCL G9 |
| Keyboard | TCA8418 | I2C 0x34, INT G11 |
| Audio codec | ES8311 | I2C 0x18, I2S SCLK G41 / LRCK G43 / DSDIN G42 / ASDOUT G46 |
| IMU | BMI270 | I2C 0x69 (SDO=High, measured in P0) |
| IR transmitter | IR LED | G44 |
| microSD | — | SPI: CLK G40, MOSI G14, MISO G39, CS G12 |
| Battery voltage | divider + ADC | G10 |
| G0 button | — | GPIO0 (enters download mode; usable as an input after boot) |
| RGB LED | — | power G38 (shared with the backlight), data pin **to be confirmed** |

### 2.2 External expansion ports

| Port | Pins | Notes |
|---|---|---|
| Grove | G1, G2, 5V, GND | analog, PWM, 1-wire |
| EXT 14P | SPI SCK G40 / MOSI G14 / MISO G39 / CS G5 | **same bus as the SD card** |
| | I2C G8 / G9 | **shared with the internal I2C bus** |
| | UART TX G13 / RX G15 | GPS, RS485, etc. |
| | G3, G4, G6 | general-purpose GPIO |
| | 5VIN, 5VOUT, GND | power |

- Signal level is 3.3 V. Grove power is 5 V, so check modules with 5 V pull-ups before connecting them.
- Servos, relays and motors use a separate supply; only GND is shared.

### 2.3 Equipment

| Item | Use | Priority |
|---|---|---|
| Logic analyzer (cheap 24 MHz 8 ch + PulseView) | checking bus waveforms | **required** |
| Jumper wires, breadboard, Grove↔Dupont cables, multimeter | connecting external modules, checking voltages | required |
| Level shifter, external 5 V supply | 5 V modules, actuators | depends on the module |

## 3. Platform design

### 3.1 Device GUI (keyboard)

| Menu | Contents |
|---|---|
| **Apps** | apps in SD `CardputerIDE/apps` (language and size shown) → Enter runs, output on the screen console. Esc/G0 stops |
| **WebIDE** | three buttons Hotspot / Wi-Fi / USB (Wi-Fi in the middle) and a Settings button (address, password). One status line for the selected way. WebIDE mode: the web server runs only while it is started from here; Esc stops it (no idle timeout since 0.12.1), no deep sleep while it runs |
| **Files** | the SD card: folders first, sizes, Enter opens (folders, apps run, text opens in the editor), Tab = actions (open in editor, rename, delete, copy, cut, paste, new file / folder, info, USB drive), letters jump to names. System files are dim and ask twice. The editor is vim-style (normal / insert / `:` commands, undo / redo, search, counts), files up to 32 KB, bigger or binary ones read-only; it is not in the home menu |
| **Network** | Wi-Fi on / off, scan & join (keyboard password entry), saved networks, status |
| **Tools** | six categories as buttons (like WebIDE). **Wi-Fi**: scanner (every BSSID, details), channels graph, signal meter (with beep), ping, speed test (HTTPS download), devices on the LAN (mDNS). **BLE**: scanner (names, makers, iBeacon / Eddystone), keyboard (HID over GATT, pairs and remembers), serial (Nordic UART). **Ports** (Grove G1/G2): serial terminal, I2C scan, I2C register explorer, GPIO tester (input, output, voltage, PWM, servo; Grove G1/G2 and top header G3, G4, G5, G6, G13, G15), voltmeter (G1-G6, divider ratio, min / max / avg, graph, CSV log), 2-channel logic analyzer. **Audio**: speaker, microphone, spectrum (FFT), recorder (WAV on the SD card). **Sensors**: motion sensor, level. **Device**: keyboard, display, IR remote, SD card speed. Every tool sets itself up when it opens and frees everything when it closes; Bluetooth runs only inside its tools (controller code in flash) |
| **Settings** | display & power, USB port (network / serial), USB drive (the SD card as a drive on the computer), auto start (an app right after boot; Esc skips it, turns off after two crashes in a row), system monitor (memory, chip temperature, battery graph, Wi-Fi, SD), check for updates, self-test, reboot, reboot for flashing, about |

Button rules on every screen: rows that open something end in `>`, rows with a value to step through show `< value >`, information lines are dim and can't be selected.

### 3.2 Network and WebIDE

- At boot it joins whichever saved access point is in range.
- Hotspot: SSID `CardputerIDE-xxxx`, a random password per device, shown as text. Joining opens the IDE automatically (captive portal).
- Access point and hotspot can be on at the same time.
- The WebIDE server always runs in the background on every path. Address: the IP or `cide.local`.
- **Wi-Fi passwords are stored in NVS in the dedicated `cide` namespace** (separate from Launcher data). They can be set from the web too.
- USB is not used for web access. USB stays for the JTAG debugger and logs (`idf.py monitor`).

### 3.3 Web IDE (served from `CardputerIDE/www` on the SD card)

- Editor: CodeMirror 6 (light, works on tablets), optional Vim keys
- New app: **pick a language (C / Python)** → template created
- C build: compiled with xcc (WebAssembly build) inside a browser Web Worker. Errors are shown on their lines
- Saving: sources in `CardputerIDE/src/<app>/`, executables in `CardputerIDE/apps/<app>.wasm` or `.py`
- Run and stop buttons, output console (live)
- Side panel: lesson tasks, datasheet links, pin map
- Hardware panel: I2C scan, memory, running app status
- Compiler files are cached in the browser (IndexedDB) so later starts are instant

### 3.4 App API (common to C and Python)

| Area | C (same names as ESP-IDF) | Python |
|---|---|---|
| GPIO | `gpio_config`, `gpio_set_level`, `gpio_get_level` | `gpio.config()`, `gpio.set_level()` … |
| I2C | `i2c_new_master_bus`, `i2c_master_bus_add_device`, `i2c_master_transmit_receive` … | `i2c` module |
| SPI, LEDC, RMT, UART, I2S, ADC | added step by step as the lessons progress | added in the same order |
| Time | `vTaskDelay`, `xTaskGetTickCount`, `esp_timer_get_time` | `time` |
| Registers | `REG_READ`, `REG_WRITE`, `REG_SET_BIT` … (peripheral addresses only) | `reg.read()`, `reg.write()` |
| Interrupts | platform ISR → app queue (`cide_event_wait`) | callbacks |
| Screen and keyboard | helper functions `pf_lcd_printf`, `pf_kbd_get` when not handed over | same features |

Handing over hardware (`PF_CLAIM`), cleanup checks, forced stop and crash reports keep the v0.3 design.

Since 0.12.0 (`components/pf_appapi`, shared by both languages): C apps get ESP-IDF's LEDC, ADC oneshot + calibration, I2C master, `esp_lcd` panel and `esp_codec_dev`, plus an esp-bsp style `bsp/esp-bsp.h`; Python apps get `machine` (Pin, PWM, ADC, I2C, I2S), `framebuf`, `random`, `lcd` and `cardputer`. Paired C/Python tutorials live in `web/tutorials/`. Since 0.12.3 the IDE shows hover info and goes to definitions from the same headers and from `sdk/python/*.pyi` stubs.

### 3.5 Component layout

```
firmware/components/
├─ pf_board/    pin map, buses, resource ownership
├─ pf_ui/       LCD, keyboard, menu screens
├─ pf_log/      log ring buffer (forwarded to the IDE console)
├─ pf_net/      Wi-Fi STA/AP, NVS credentials, mDNS, captive portal, HTTP/WebSocket
├─ pf_runner/   app task, cleanup checks, stop
├─ pf_wasm/     WAMR + native API with ESP-IDF names + minimal WASI
├─ pf_python/   MicroPython (embed port) + the same API
└─ pf_loader/   ELF apps (native mode, existing)
web/            IDE sources (build output is copied to SD CardputerIDE/www)
sdk/            headers for C apps (ESP-IDF shape), Python stubs
```

## 4. Curriculum (done by the user)

Each lesson has a task description (`README.md`), the datasheet sections to read and starter code with blanks in `lessons/Lxx/`. Solutions aren't provided by default; ask for hints when stuck. Checking is done with logs and logic analyzer waveforms.

| Lesson | Topic | What you learn | How to check |
|---|---|---|---|
| L01 | GPIO | pin setup, IO MUX and the GPIO matrix, comparing the `gpio` driver with writing registers (`GPIO_OUT_W1TS_REG`) directly | blinking backlight, comparing the toggle speed of both ways on a waveform |
| L02 | Timers and interrupts | `gptimer`, rules for writing ISRs, ISR→task notification, button debounce | measuring ISR latency |
| L03 | I2C basics | bus setup, START/ACK/NACK, repeated START, address scan, reading chip ID registers | 0x18/0x34/0x69 answer, reading the waveform |
| L04 | Keyboard (TCA8418) | register map, key matrix setup, INT pin, event FIFO | key presses printed as events |
| L05 | LCD (ST7789) | SPI setup, init command sequence, 135×240 window offset, DC pin, DMA transfers | filling the screen, bitmap font output, measuring speed |
| L06 | PWM (LEDC) | computing frequency, resolution and duty | backlight brightness control, checking the duty on a waveform |
| L07 | Infrared (RMT) | NEC protocol frames, 38 kHz carrier, RMT encoder | controlling a real TV |
| L08 | Audio (I2S + ES8311) | clock tree (MCLK/BCLK/LRCK), codec register init, DMA buffers | playing a sine wave and WAV, recording from the mic |
| L09 | IMU (BMI270) | the tricky init with a config blob upload, FIFO, interrupts | live tilt display |
| L10 | ADC | calibration, divider math, noise filtering | comparing with a multimeter |
| L11 | FreeRTOS design | splitting tasks, queues, mutexes, priorities | a mini app combining keyboard + LCD + IMU |
| L12 | External I2C sensor | adding a device to a shared bus, CRC, bus recovery | writing a driver from the datasheet alone |
| L13 | Actuators | servo PWM, WS2812 (RMT timing), relays | driving real hardware |
| L14 | UART devices | event queue, ring buffer, GPS NMEA or Modbus RTU (CRC16) | no data loss during continuous reception |
| L15 | External SPI device | sharing the bus with the SD card, CS handling | both working at once |

Lessons after L12 are settled according to the modules at hand.


> Lessons use C WebAssembly mode by default. Advanced tasks that need direct register pointers or hand-written ISRs use native ELF mode (Mac + `cide`).

## 5. Milestones

| # | What | How to check |
|---|---|---|
| P0–P1 | ✅ platform boots, screen, I2C and SD checked, ELF apps run | done |
| P2 | 🔶 Wi-Fi (temporary `wifi.txt`) + HTTP + `cide run` | builds; not yet checked on the device |
| P3 | ✅ WebAssembly apps run (WAMR) — [results](notes/P3-results.md) | done |
| P4 | Device GUI: keyboard driver, menus, Apps list / run / stop | on the device |
| P5 | 🔶 Network: NVS storage, scan and keyboard entry, hotspot + QR, auto connect, captive portal — [test](P5-TEST.md), [results](notes/P5-results.md) | access point side done on the device; hotspot and captive portal left |
| P6 | 🔶 Web IDE v1: new app (C), browser compile, save, run, console — [results](notes/P6-results.md) | Mac ✅, iPad and Android left |
| P7 | Python apps: built-in MicroPython, language choice in the IDE, same API | on the device |
| P8 | API extensions (I2C → LEDC → RMT → SPI → UART → I2S → ADC) + lesson material | as lessons progress |

## 6. Deployment rules — keep the Launcher

- **No `idf.py flash`.** The platform puts an app-only `.bin` on the SD card and installs it with the Launcher.
- No data partitions of its own. Apps, sources and IDE files live in `CardputerIDE/` on the SD card.
- NVS uses only the `cide` namespace (Wi-Fi credentials, settings).

## 7. Risks

| Risk | Mitigation |
|---|---|
| WAMR runs out of memory without PSRAM | measure in P3. Minimal interpreter settings, per-app memory limit |
| Compiling fails on iPad Safari or low-end Android | check on real devices early in P6 (likely fine with a 349 KB compiler) |
| xcc is a personal project and may have bugs | regression tests with lesson code; work around or contribute when needed |
| Struct layout differs between wasm32 and ESP32 | platform bindings convert field by field, pinned down by tests |
| MicroPython grows the firmware and RAM use | minimal feature build, measured |
| Firmware grows as features are added | loose limit since the Launcher sizes partitions to the app. Tracked with `idf.py size` |

## 8. Decisions

- Access: access point (STA) + own hotspot (AP). No web access over USB (keeps the debugger)
- Build: in the browser (C → WebAssembly, xcc)
- Run: WAMR (C), MicroPython (Python), elf_loader (native)
- App API: same names and signatures as ESP-IDF
- Wi-Fi credentials: NVS `cide` namespace
- Web IDE files: SD card `CardputerIDE/www`

## 9. Open questions

- Which tablet models to test (iPad / Android)
- Model names of the external modules at hand (for lessons L12+)
- RGB LED data pin

## References

- Cardputer-Adv docs: https://docs.m5stack.com/en/core/Cardputer-Adv
- ESP32-S3 Technical Reference Manual, ESP-IDF Programming Guide
- xcc (C → WebAssembly compiler): https://github.com/tyfkda/xcc
- WAMR: https://components.espressif.com/components/espressif/wasm-micro-runtime
- MicroPython embed port: https://github.com/micropython/micropython/tree/master/ports/embed
- espressif/elf_loader: https://components.espressif.com/components/espressif/elf_loader
- M5Launcher: https://github.com/bmorcelli/Launcher
