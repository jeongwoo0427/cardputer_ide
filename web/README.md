# Web IDE

The development environment that the Cardputer serves from `CardputerIDE/www` on its SD card, for C and Python apps. One browser does it all: edit → compile → upload → run → read the output.

- Editor: CodeMirror 6, C and Python highlighting, optional Vim keys
- Compiler: xcc (`cc.wasm`) runs in a browser Web Worker. The file system lives in memory (`src/wasi.js`, a minimal WASI)
- Calling a function the device doesn't have is reported as an error before upload (`DEVICE_IMPORTS` in `src/compiler.js`, kept in sync with `pf_wasm.c` / `pf_wasm_dev.c`)
- Apps: any folder with an `app.json` (see Projects below); installed apps: `CardputerIDE/apps/`

| Keys | Action |
|---|---|
| Ctrl/⌘+S, Vim `:w` | save |
| Ctrl/⌘+B, Vim `:make` | build: compile and check (errors are shown on their lines) |
| Ctrl/⌘+Enter, F5 | build and run on the Cardputer (not installed) |
| toolbar ⤓, Vim `:install` | install on the Cardputer's Apps screen |

## Synth (sound for apps)

`synth.h` in C and the `synth` module in Python play notes and melodies with the Synth app's sound engine (two oscillators, filter, envelope, LFO, 8 notes at once). Tutorial 18 shows it all.

```c
synth_instrument("epiano");                       // or bass, pad, chip ... or a sound saved in the Synth app
synth_play("T120 C4 E4 G4 C5:2  C4+E4+G4:2");     // returns at once
synth_wait();
```

Music text: `C4` a note (octave optional), `:2` / `:1/2` its length in beats, `C4+E4+G4` a chord, `R:1` a rest, `T140` tempo, `V80` loudness, `@bass` a sound, `#` a comment, `|` bar lines (ignored). Melodies recorded in the Synth app play with `synth_play_file("melody-0001")`; `synth_set("cutoff", 800)` turns a knob; `synth_note_on(60, 100)` / `synth_note_off(60)` play single notes.

## Charts (CSV files)

A `.csv` file opens as charts: one per column, on a shared time axis (the `t_s` column, else the row number). The Cardputer's **Apps → Logger** writes such files to `CardputerIDE/logs`.

- Hover: every column's value at that moment; drag: zoom in, double-click: all of it; the chips show or hide columns.
- **Open as Text** edits the file ("View: Open CSV as Chart" goes back); **Save PNG** saves the charts as a picture.
- Long logs stay quick: each pixel column draws its min and max, so short peaks still show. An empty cell (a failed reading) is a gap in the line.

## Python

The **PYTHON** tab of the bottom panel (palette: "View: Python REPL") is a MicroPython prompt running on the Cardputer: type a line, see the result. Enter starts it; the Cardputer shows the same session on its screen.

- Enter runs the line; a block (`def`, `for`, `if` ...) continues with `...` and is indented for you; an empty line ends it. Backspace in the indentation goes back one level.
- Tab completes names (`math.s` → `sin sqrt`); ↑ / ↓ history (kept in this browser); Ctrl+C stops running code; pasting several lines sends them in order.
- The same modules as apps (`machine`, `lcd`, `cardputer`, `time`, files on the SD card, ...); `import` of your own files works in apps, not here. Restart starts a fresh interpreter; Stop ends it.
- On the Cardputer without a browser: **Apps → Python** (Esc at the prompt leaves).

## Screen

The **SCREEN** tab of the bottom panel (palette: "View: Cardputer Screen") shows the Cardputer's screen live: the WebIDE screen, or the app you ran from the IDE (the web server runs only while the WebIDE is open on the Cardputer). A still app screen appears once the app draws again.

- Click the screen, then type: keys go to the Cardputer (letters, Enter, Esc, Backspace, Tab, Delete, arrows, F1-F12, Ctrl / Alt). ⌘ shortcuts stay with the IDE; click elsewhere to type in the IDE again.
- **G0** and **Esc** buttons press those keys; **Screenshot** saves a PNG at 2× (Shift-click: 1×); zoom: Fit or 1×-4×; **Pause** stops the updates.
- The Cardputer keeps a copy of its screen only while the tab is open (64 KB; 32 KB with fewer colours when memory is short) and drops it 10 s after the tab closes.

## Build and install

```sh
git clone https://github.com/tyfkda/xcc ~/xcc && make -C ~/xcc wcc-gen2   # cc.wasm, once
cd web
npm install
node build.mjs            # -> dist/*.gz (about 380 KB in total)
node deploy.mjs           # copies to CardputerIDE/www on the device's SD card (CIDE_HOST=<ip> works)
```

`http://cardputer-ide.local/` opens the IDE, `/wifi` the Wi-Fi setup. Without the IDE files, `/` shows the Wi-Fi setup too.

## Settings and keys

Settings live on the SD card in `CardputerIDE/ide/settings.json` (Settings page: ⌘, ; JSON: "Preferences: Open settings.json").

```json
{
  "vim": true, "fontSize": 13.5, "tabSize": 4, "wordWrap": false,
  "readOnly": ["CardputerIDE/www", "CardputerIDE/cardputer_ide.bin", "CardputerIDE/apps"],
  "keybindings": { "app.build": ["ctrl+shift+k"] }
}
```

- `readOnly`: shown dimmed at the bottom of their folder; editing, renaming, moving or deleting asks once more.
- `keybindings`: command id → keys (replaces the defaults for that command). `mod` = ⌘ on macOS, Ctrl elsewhere;
  `"ctrl+w h"` is a two-key chord. Record keys on the Settings page (✎ / ＋), reset with ↺.

Defaults (⌘ = mod):

| Keys | Action |
|---|---|
| ⌘↵ / F5 | build & run · ⌘⇧↵ run without building · ⇧F5 / ⌘. stop · ⌘⇧F5 restart |
| ⌘B | build: compile and check, nothing is uploaded (Install also converts the project's icon → `CardputerIDE/apps/<id>.icon`) |
| ⇧⌥F | format document (C: re-indent; all: tabs→spaces, trailing spaces) · ⌘/ comment · ⌃G go to line |
| ⌘P / ⌘⇧P / F1 | quick open / commands · ⌘, settings · ⌘K ⌘S shortcuts |
| F12 / ⌘-click | go to definition · ⌥← / ⌥→ back / forward · ⌘K ⌘I info under the cursor · ⌘⌥I add missing #includes |
| ⌘J panel · ⌘⇧E explorer · ⌘⌥B side bar · ⌘= / ⌘- font size · ⌥Z word wrap |
| vim leader (Space; settings.json `"leader"`) | Space h (or K) info under the cursor: declaration, description, local variables and parameters · Space l format document · Space alone lists the leader keys |
| vim jumps | ⌃O back · ⌃I forward (also ⌃T back), across files: go to definition, file switches, G / gg / search / % … · without vim: ⌥← / ⌥→ |
| vim mode | ⌃h explorer · ⌃l editor · ⌃j panel · ⌃k back up (also ⌃w h/j/k/l) · ⇧H / ⇧L previous / next tab · ⇧T close tab · `gt` `gT` · `gd` go to definition, ⌃T back · `:w :wa :make :run :install :stop :format :q` |
| explorer focused | j/k move · l/Enter/o open · h close · Tab open keep focus · a new (end with `/` = folder) · r rename · d delete · y / ⇧Y copy name / path · ⇧R refresh · ⇧W collapse · gg / ⇧G · ⇧Enter run app · q back to editor |
| panel focused | j/k · Enter open problem · ] / [ next / previous tab · c clear · q close |

## Run and Install

- **Build** (Ctrl/⌘+B) compiles and checks; nothing goes to the Cardputer.
- **Run** (Ctrl/⌘+Enter) builds, uploads to a hidden slot (`CardputerIDE/.run`, one app at a time) and runs it there. The app does not show up on the Cardputer's Apps screen.
- **Install** (toolbar ⤓, `App: Install on Cardputer`, Vim `:install`) puts the build in `CardputerIDE/apps`, the Apps screen, with the app's name. The project label marks installed apps (✓) and ones changed since they were installed (↻); `App: Remove from Cardputer` takes one off again.

## Projects

An app is a folder with an `app.json`, anywhere on the SD card:

```json
{ "name": "Snake Game", "id": "snake", "main": "main.c", "icon": "icon.png" }
```

| Field | |
|---|---|
| `name` | shown in the IDE and on the Cardputer's Apps screen (its font has A-Z only: other letters show as `?`) |
| `id` | the installed file `CardputerIDE/apps/<id>.wasm` / `.py`: letters, numbers, `_`, `-` (made from the name when left out) |
| `main` | the start file. `.c`: every `.c` / `.h` under the folder is built, sub-folders too (a sub-folder with its own `app.json` is a separate app). `.py`: runs this file; it imports the `.py` files next to it |
| `icon` | optional picture for the Apps screen (`icon.png` next to `app.json` is used too) |

Build, Run and Install act on the project of the open file: the nearest `app.json` above it. The label next to the logo shows that project (click it for Run, Build, Install, Open app.json, Go to Project…); a file outside any project (an SDK header, settings.json) keeps the last one, shown as "last used". The status bar shows the open file's own project. **App: New App…** makes a folder with an `app.json` and a start file; **App: Go to Project…** (or `@` in the command palette) lists every project on the card. Project folders show `▣` and their name in the explorer.

## Device API

Apps talk to the hardware through real ESP-IDF APIs (C, compiled to WebAssembly in the browser, run by WAMR on the device) or MicroPython (run by the firmware's MicroPython). The calls go to the real drivers on the Cardputer.

| | C (`sdk/c/include`) | Python |
|---|---|---|
| GPIO | `driver/gpio.h` | `machine.Pin` |
| PWM | `driver/ledc.h` | `machine.PWM` |
| ADC | `esp_adc/adc_oneshot.h`, `adc_cali_scheme.h` | `machine.ADC` (`read_u16`, `read_uv`) |
| I2C | `driver/i2c_master.h` (internal bus 8/9, Grove 2/1) | `machine.I2C(0)` internal, `I2C(1)` Grove |
| Display | `esp_lcd_panel_ops.h` + `bsp_display_new()` | `lcd` (+ `framebuf`, `lcd.blit_buffer`) |
| Keyboard | `bsp_keyboard_read()`, or the TCA8418 over I2C after `bsp_keyboard_init()` | `cardputer.read_key()`, or `machine.I2C` after `cardputer.keyboard_init()` |
| Audio | `esp_codec_dev.h` + `bsp_audio_codec_speaker_init()` / `_microphone_init()`; `bsp_audio_volume()` reads the user's volume | `machine.I2S` + `cardputer.speaker_volume()`; `cardputer.volume()` reads the user's volume |
| Motion | BMI270 over I2C after `bsp_imu_init()` | `machine.I2C` after `cardputer.imu_init()` |
| Board | `bsp/esp-bsp.h` (pins, colours, helpers) | `cardputer` (pins, addresses, key codes) |
| Files | `stdio.h` / `unistd.h` / `sys/stat.h` (WASI) under `/sdcard` | `open()`, `os` (cwd `/sdcard`), `json` |
| Network | `esp_http_client.h` (HTTP and HTTPS, `esp_crt_bundle.h`) | `requests` (`get`, `post`, … `.json()`) |
| LED strips | `led_strip.h` (WS2812 / SK6812) | `neopixel` |
| Servos | `iot_servo.h` (header only, on LEDC) | `servo` library |
| IR remote | `ir_remote.h` (NEC and raw, send on G44, receive on a free pin) | `ir` |
| Grove sensors | `sht3x.h` (SHT3x / SHT4x), `bmp280.h` (header only, on I2C) | `sht3x`, `bmp280` libraries |

Files are limited to `/sdcard`; imports still come only from the app. The Python libraries (`sdk/python/lib/*.py`: servo, sht3x, bmp280) are plain Python: the IDE adds the ones an app imports to its bundle, and go to definition opens them.

Anything an app takes (display, backlight, PWM, I2C, keyboard, audio, files, HTTP connections, RMT channels) is given back when it ends. Stopping: Esc or G0 on the Cardputer always stop an app (also one that reads the keyboard or the keyboard chip itself), or Stop in the IDE.

## Tutorials

`web/tutorials/` holds eighteen lessons, each in C and in Python with the same topic: hello, button, backlight, display, text, keys, keyboard chip, sound, battery, motion, game, files, web, LED strip, servo, IR remote, ENV sensor, synth. `build.mjs` bundles them (`src/tutorials.gen.js`); the IDE writes them to `CardputerIDE/src/tutorials/` the first time it opens. `Tutorials: Restore Originals` writes them again (and tells you on start when the bundled set is newer). Deleting the folder turns them off until the next Restore (`CardputerIDE/.tutorials` keeps the version and the off flag).

## Tablets and UI scale

Settings > Editor > UI scale (or ⌘= / ⌘- / ⌘0) sizes the whole IDE, text included; each browser keeps its own. Touch screens start at 125%. In a narrow window (a tablet held upright) the side bar is a drawer; a long press opens context menus, and the status bar has Info, Definition and Back buttons.

## Code navigation

- **Autocomplete** (C and Python) from the same index: SDK functions (picking one adds its `#include`), struct fields after `.` / `->` and in `{ .field = }`, module members, `#include` / `import` names.

- **Info under the cursor**: Vim **Space h** (or K), Ctrl/Cmd+K Ctrl/Cmd+I without Vim; also local variables and parameters, with their type.
- **Hover info**: rest the mouse on a function, macro, type, enum value, struct field or Python module member to see its declaration and its description (Settings > Editor > Hover info).
- **Go to definition**: F12, Ctrl/Cmd+click, or Vim `gd`. SDK headers and the Python module stubs open as read-only `sdk:` tabs; the app's own files open normally. **Alt+Left** / **Alt+Right** (Vim **Ctrl+O** / **Ctrl+I**) walk the jump list. On an `#include` line it opens that header; on an `import` line, that module.
- **Missing #include**: when the live check says a name is undeclared and an SDK or C library header declares it, the error says which header, and the lightbulb / `Edit: Add Missing #includes` (Ctrl/Cmd+Alt+I) adds the line.
- Python: `import x as y`, `from x import a`, and variables made by a class (`button = Pin(...)`, then `button.value()`) are followed.
- The index is built in the browser from the files in `toolchain.bin` (`sdk/c/include`, the C library headers, and `sdk/python/*.pyi`, stubs that describe the device's Python modules) plus the app's own files. Keep the stubs in sync with `moddev.c` / `modcide.c`.

## Live check

Errors are marked while you type (0.7 s after typing stops), all in the browser's compiler worker; the Cardputer does no work (a header a C file includes is read from it once).

- **C**: the browser compiler (xcc) compiles the open file on its own (`-c`). A file with `main` that is the app's only `.c` is also linked, so calls the device doesn't have (`fopen`, ...) are marked too. A missing `;` is put at the end of the line that needs it.
- **Python**: `pycheck.wasm` is the firmware's own MicroPython (same generated sources and `mpconfigport.h`) built as a compile-only WASI program by `tools/build-pycheck.sh` (wasi-sdk 25). It gives the same `SyntaxError` the device would, and nothing runs. Imports that are neither a device module (`web/src/pymodules.js`, generated from the firmware) nor a `.py` next to the file nor an SDK Python library get a warning.
- Builds of Python apps use the same check and stop on a syntax error.
- Settings > Editor > Live check turns it off.

## Settings dialog

The gear at the bottom left opens one dialog for everything (⌘, ; the moon/sun button above it switches dark / light / system):

| Tab | What |
|---|---|
| Editor | theme, live check, hover info, auto save, vim, font size, tab size, word wrap |
| Keyboard Shortcuts | every command; record keys, reset |
| Files | read-only list (`readOnly` in settings.json) |
| Display & Power | Cardputer brightness (live preview), dimmed brightness, dim / screen off / deep sleep after (default 1 min / 10 min / 1 h, the same on battery and USB). Activity = keys or IDE actions (save, build, run, upload, settings); no deep sleep while WebIDE runs on the Cardputer (it runs until Esc) |
| Network | mode (Wi-Fi / Off; the hotspot is started from the Cardputer's WebIDE screen and lasts one session), Wi-Fi status, saved networks (connect / forget), scan + join |
| Password | set / change / remove the web password, sign out |
| Device & Updates | firmware, battery, check for updates, install from file, reboot, reboot for flashing |

Device API behind it: `GET/PUT /device`, `POST /device/preview|password|sleep`, `/wifi/status|scan|join|forget`.
