# CardputerIDE

Write C and Python apps in your browser and run them on the **M5Stack Cardputer ADV**. The Cardputer serves the IDE itself: no toolchain to install, just a browser.

**[Install CardputerIDE →](https://jeongwoo0427.github.io/cardputer_ide/)**

## Features

- **Web IDE** served by the Cardputer: editor with Vim keys, file explorer for the SD card, live error checking, hover info and go to definition. The **Python** panel is a REPL running on the Cardputer; the **Screen** panel shows the Cardputer's screen live and sends your keyboard to it.
- **C apps** use ESP-IDF APIs (`driver/gpio.h`, `driver/i2c_master.h`, `esp_lcd`, …). They are compiled to WebAssembly in the browser and run sandboxed on the device.
- **Python apps** run on MicroPython with `machine`, `framebuf` and board modules for the display, keyboard and sensors.
- **Parts and network for apps**: files on the SD card, HTTP/HTTPS, WS2812 LED strips, servos, IR remote send/receive, Grove ENV sensors, the synthesizer (`synth_play("C4 E4 G4")`).
- **Tutorials**: eighteen lessons, each in C and Python: GPIO, PWM, display, keyboard, I2C, sound, ADC, motion sensor, a small game, files, the web, LED strips, servos, IR, a weather station and the synthesizer.
- **On the device**: a home screen of WebIDE, Apps and Settings, plus the apps you pin there. Apps holds the system apps (Calculator, Clock, Files, Keyboard Mode, Lab, Logger, Messenger, Music, Python, Remote, Synth) and yours, in a grid you can rearrange: Messenger chats and talks walkie-talkie style with Cardputers nearby (ESP-NOW, no router; not encrypted), Music plays MP3 and WAV files from `CardputerIDE/music`, Synth is a small instrument designer you play on the keyboard (and apps can `play("C4 E4 G4")` with its sounds), Clock has a stopwatch, a timer and world time, Logger records sensors to CSV files that the WebIDE draws as charts, Python is an interactive MicroPython prompt, Keyboard Mode makes the Cardputer a USB or Bluetooth keyboard, Remote learns and sends IR remote buttons, Calculator covers expressions, programmer, electronics, units, everyday sums and graphs, Lab has Bluetooth tools, a GPIO tester, voltmeter, logic analyzer and more; Files has the file manager, text editor and USB drive mode.
- **Updates over the air**, with automatic rollback if a new version fails to start.

## Getting started

You need a Cardputer ADV, a microSD card, and Chrome or Edge on a computer for the first install.

1. **Install**: open the [install page](https://jeongwoo0427.github.io/cardputer_ide/), connect the Cardputer while holding **G0**, and click *Install*.
2. **Connect to Wi-Fi**: on the Cardputer, **Settings → Network → Scan & join**. The web IDE downloads to the SD card the first time.
3. **Open the IDE**: on the Cardputer, **WebIDE** → *Wi-Fi*, *Hotspot* or *USB*, then open the address it shows (usually `http://cardputer-ide.local/`).
4. **Run a tutorial**: open `src/tutorials/01_hello_c/main.c` and press **Run** (Ctrl/Cmd+Enter).

**Run** starts an app on the Cardputer without installing it. **Install** adds it to the Apps screen. **Esc** or **G0** on the Cardputer stops a running app.

Updates: **Settings → Check for updates** on the Cardputer.

Volume: **Fn+[** / **Fn+]** anywhere, apps included (10 steps, down to mute), or **Settings → Volume**. One volume for every sound; the Clock timer still rings when muted. Brightness: **Opt+[** / **Opt+]** anywhere (not in Keyboard Mode, where Opt is the computer's Cmd/Win key).

## Troubleshooting

- **A tablet or phone does not see the Cardputer on USB** (WebIDE over USB, Keyboard Mode, USB drive): set the Cardputer's power switch to **OFF** so it runs on the cable's power, then plug it in. Some Android tablets only take the host role then; computers work either way. A USB-C OTG adapter (to USB-A) on the tablet may help too.
- **Installed another firmware and came back?** Everything on the SD card is still there (apps, projects, sounds, logs). The Cardputer's own settings (Wi-Fi networks, web password, time zone, display, volume, power, USB) live in its flash, so they work without a card; they are also copied to `CardputerIDE/device-settings.txt` on the SD card whenever they change, and put back by themselves when the Cardputer starts with none. If the other firmware left the flash settings in a form this one can't read, they are cleared and the copy comes back the same way (the Cardputer tells you once); set the web password again, it is not in the copy. That file holds the Wi-Fi passwords in plain text.
- **Where are the apps' settings?** On the SD card, with the things they belong to: `CardputerIDE/config/<app>.txt`, one `key = value` per line (apps order and home pins in `apps.txt`, then `clock.txt`, `logger.txt`, `messenger.txt`, `remote.txt`). You can read or edit them in the WebIDE; without a card the apps start with their defaults.
- **The WebIDE opens although the Cardputer says it waits for the cable**: the browser reached it over Wi-Fi (the WebIDE answers on Wi-Fi and USB alike). The status line shows the way: `browser connected (USB / Wi-Fi / hotspot)`.

## Documentation

| | |
|---|---|
| [Web IDE](web/README.md) | editor, keys, settings, Run and Install, live check, code navigation |
| [Tutorials](web/tutorials/README.md) | the lessons and what each one covers |
| [C SDK](sdk/c/include) · [Python modules](sdk/python) | the APIs apps can use |
| [Architecture](docs/ARCHITECTURE.md) | how the firmware, runtimes and IDE fit together |
| [Building from source](docs/BUILDING.md) | firmware and web IDE builds |
| [Changelog](CHANGELOG.md) | changes by version |

## Built with

[ESP-IDF](https://github.com/espressif/esp-idf) · [WAMR](https://github.com/bytecodealliance/wasm-micro-runtime) · [MicroPython](https://github.com/micropython/micropython) · [xcc](https://github.com/tyfkda/xcc) · [CodeMirror](https://codemirror.net/) · [minimp3](https://github.com/lieff/minimp3)
