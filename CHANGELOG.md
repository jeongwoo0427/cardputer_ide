# Changelog

## 0.26.2

- Music: much more audio buffered (130 ms at 44.1 kHz instead of 46 ms) and the player's task runs at a higher priority, against dropouts from slow SD reads.
- Music: `i` shows how decoding keeps up: its load, the slowest read of the last second, and how often the speaker ran dry.
- Every speaker channel now plays silence when it runs dry, instead of repeating its last buffers (a harsher noise).

## 0.26.1

- Music: fixed a crash (PANIC) when an MP3 started. Opening a file decoded its first frame in the UI task, and the MP3 decoder needs about 16.6 KB of stack there, more than the UI task has (8 KB). Opening now reads the frame header only; all decoding is in the player's own task, whose stack is now 24 KB.

## 0.26.0

- Music app: plays MP3 and WAV files from `CardputerIDE/music` (made at start), in name order. Enter or Space pauses, < > jump 10 s, ; . previous / next, r repeats (off, all, one); a scrolling level graph and progress. MP3 at 8-48 kHz, mono or stereo, any bitrate (ID3 tags skipped); WAV PCM 8 or 16 bit. Plays only while it is open. Files opens .mp3 / .wav files in it too (the folder becomes the list).
- Brightness: **Opt+[** / **Opt+]** anywhere, 10 % steps (a sun and the level show in the title bar). In Keyboard Mode Opt+[ ] still goes to the computer.
- The home screen shows both keys: Fn+[ ] volume, Opt+[ ] brightness.

## 0.25.0

- Volume: one level for every sound, 10 steps down to mute. **Fn+[** / **Fn+]** change it anywhere, apps included (the title bar shows the level for a moment, and a muted speaker while muted); also **Settings → Volume** and the WebIDE's **Display, Sound & Power**. The home screen shows the keys.
- Synth, Messenger, the Recorder and the speaker test play at that volume (Synth's own volume is gone: [ and ] there change the one volume). The Clock timer still rings when muted.
- Apps: `speaker_volume()` / `esp_codec_dev_set_out_vol()` is now a share of the user's volume; new `cardputer.volume()` (Python) and `bsp_audio_volume()` (C) read it.
- Settings the firmware can't read (left by another firmware, or a full NVS) are cleared at boot and the copy on the SD card comes back, so settings are kept again. The Cardputer says so once; set the web password again.

## 0.24.0

- Apps' settings now live on the SD card, in `CardputerIDE/config/<app>.txt` (`key = value` lines you can read and edit): apps order and home pins, Clock, Logger, Messenger, Remote and Synth. They are moved from the Cardputer's flash once, on the first start of this version.
- The Cardputer's own settings (Wi-Fi, web password, display, power, time zone, USB, auto start) stay in its flash, with the copy on the SD card as before.

## 0.23.2

- Settings survive a reinstall: the Cardputer copies its settings (Wi-Fi networks, time zone, display, Apps order and pins, Clock, Logger, Messenger, Synth...) to `CardputerIDE/device-settings.txt` on the SD card when they change, and restores them at start when it has none (for example after another firmware wiped them). The file holds the Wi-Fi passwords in plain text; the web password is not copied
- The SD card was never erased by an install or reinstall; the install page now says so correctly (Erase device clears only the settings inside the Cardputer)

## 0.23.1

- About 37 KB more free memory: Messenger and Synth keep their buffers only while they are open (0.22 and 0.23 held them all the time)
- Messenger: fixed sending voice as a flood of tiny packets (a buffer-size mistake in the 0.23.0 code, found in testing)
- WebIDE screen: the status line tells how the browser is connected: `(USB)`, `(Wi-Fi)` or `(hotspot)`
- WebIDE over USB, Keyboard Mode (USB) and USB drive: after 10 s without a connection, a hint for tablets: set the power switch to OFF (some Android tablets only see the Cardputer when it runs on the cable's power)

## 0.23.0

- **Messenger** in Apps: chat and walkie-talkie voice with Cardputers nearby over ESP-NOW (no router or network needed)
  - Type and press Enter to send; hold Tab to talk, let go to listen (one talks at a time). "Bob is here / left" as Cardputers come and go
  - Your name, a room (same room = same chat) and the channel (when not on Wi-Fi; on Wi-Fi the network's channel is used, shown on the screen); People nearby with their signal
  - Voice: 8 kHz, IMA ADPCM, automatic microphone gain, 150 ms of buffering; a lost packet is a short gap, not noise
  - Messages are broadcast and **not encrypted**: anyone nearby with Messenger can read and hear them
- The Cardputer stays awake while Messenger is open, so messages arrive with the screen off

## 0.22.0

- **Synth** in Apps: an instrument designer you play on the keyboard
  - Play: two rows of keys are two octaves of a piano (Z S X D C ... and Q 2 W 3 E ...), with a live oscilloscope and the keys lit; `-` / `=` octave, `[` / `]` volume, Tab the next sound
  - Knobs (Enter): 16 of them, FL Studio style: two oscillators (sine, triangle, saw, square, pulse, noise) with mix, pitch and detune; attack, decay, sustain, release; a resonant low-pass filter that the envelope opens; an LFO on pitch, filter or volume; volume. Save a sound under your own name
  - 10 sounds to start from: E.Piano, Organ, Bass, Lead, Pad, Pluck, Bell, Chip, Strings, Brass
  - Space records what you play; it is saved as music text (`synth/melodies/melody-0001.txt`). Backspace lists the melodies to play or delete
- Apps play music too: `synth_play("T120 C4 E4 G4 C5:2")` in C (`synth.h`), `synth.play(...)` in Python, with any sound (also your saved ones), knobs, single notes and the recorded melodies. Tutorial 18 (C and Python)

## 0.21.0

- **Logger** in Apps: sensor readings to a CSV file on the SD card (`CardputerIDE/logs`), every 0.1 s to 10 min, with a live graph of one column (Up / Down picks it). Sensors: battery, chip temperature, motion (accelerometer and gyroscope), sound level, Wi-Fi signal, and on the Grove port an ENV unit (SHT3x / SHT4x, BMP280) or the G1 / G2 voltages. No deep sleep while it logs
- WebIDE: `.csv` files open as **charts**: one per column, hover readout, drag to zoom, show / hide columns, save as PNG, Open as Text

## 0.20.0

- **Clock** in Apps, four pages (Tab or Left / Right):
  - Clock: big digits, the date, the time zone; H switches 12 / 24-hour
  - Stopwatch: Enter start / stop, Space lap (split and total), Backspace reset
  - Timer: type the time like a microwave (`500` = 5:00), Up / Down add or take a minute, Enter start / pause, Backspace reset. It keeps counting after you leave the Clock and rings on the speaker wherever you are (not while an app runs); a key stops it. The Cardputer does not deep-sleep while it counts
  - World: up to six of 49 cities, with today's daylight-saving rules; Enter adds a city, Backspace removes one
- The stopwatch and the timer live in RAM: a restart clears them
- Keeping the Cardputer awake (WebIDE, a Clock timer) is counted, so one ending does not let it sleep while the other runs

## 0.19.0

- **Python** in Apps: an interactive MicroPython prompt on the Cardputer: results right away, blocks with automatic indentation, Tab completion, history (kept on the SD card), Ctrl+C stops running code. A small 40-column font fits more on the screen
- WebIDE: **PYTHON** panel tab: the same prompt from the browser (`/repl`); the Cardputer shows the session too
- Between REPL statements the keyboard and the screen go back to the prompt; a drawing stays up until a key is pressed

## 0.18.0

- WebIDE: **Screen** panel tab: the Cardputer's screen live in the browser, with keys sent to it (click the screen and type), G0 / Esc buttons, zoom and PNG screenshots
- The Cardputer keeps a copy of its screen only while the Screen tab is open (`GET /screen`, `POST /screen/key`, `DELETE /screen`)

## 0.17.0

- Home screen: WebIDE, Apps, the apps you pin, Settings
- Apps: one icon grid in two sections. SYSTEM holds the built-in apps (Calculator, Files, Keyboard Mode, Lab, Remote), A-Z; MY APPS holds the installed ones, newest first. Tab on an app: Pin to Home / Unpin, Move (rearrange inside its section), Reset the section's order, Delete (my apps)
- Tools is now **Lab**, inside Apps; Network moved into Settings
- Installing from the WebIDE records the install time (`installed` in `apps/<id>.json`) for the newest-first order

## 0.16.1

- The USB port setting (Network / Serial) is gone: the cable is always the USB network plus the USB drive, so USB drive and WebIDE over USB need no restart any more
- Settings → **Reboot to USB serial** makes it a serial port until the next restart (esptool, serial log); flashing from the ROM bootloader (hold G0 while plugging in) works as before
- A Cardputer that was set to Serial starts in network mode after the update

## 0.16.0

- Home screen: **Calculator**, after Remote, with calculators by purpose:
  - Calc: type an expression (`2*(3+4)^2`, `sqrt(2)`, `sin(30)`, `4.7k`, `r = 2.2k`, `pi*r^2`); an operator first goes on from `ans`; degrees or radians; normal or SI results; history with fn+; / fn+.
  - Programmer: hex / dec / oct / bin at once with the bits, `& | ^ ~ << >>`, 8 / 16 / 32 / 64 bit, signed or unsigned
  - Electronics: Ohm's law, LED resistor (with E12 / E24 values and the power), voltage divider, resistor colour code both ways, RC filter / timing, battery life
  - Units: length, weight, temperature, area, volume, speed, data, pressure, time
  - Everyday: percent, split a bill, tax, dates / D-day
  - Graph: y = f(x), pan, zoom, fit
- History, variables, settings and the last values are kept on the SD card (CardputerIDE/calc)
- Settings: Time zone; the clock is set from the internet (SNTP) once Wi-Fi connects

## 0.15.0

- WebIDE projects: an app is any folder with an `app.json` (`name`, `id`, `main`, `icon`), anywhere on the SD card. Build, Run and Install act on the project of the open file (the nearest app.json above it); a file outside any project keeps the last one
- The app list (title bar drop-down and the Apps side view) is gone. In its place, a project label shows the target with Run / Build / Install / Open app.json / Go to Project…; the status bar shows the open file's project; project folders show their name in the explorer
- C apps build every .c / .h under the project folder, sub-folders included; Python apps start at the `main` file
- App: Go to Project… (`@` in the command palette) lists every project on the SD card; New App asks for a name, an ID and a folder
- Existing app folders and the tutorials get an `app.json` the first time the new IDE opens
- Cardputer Apps screen shows the app's name from `app.json` (written at install as `apps/<id>.json`)

## 0.14.1

- WebIDE: UI scale for the whole IDE, text included (Settings > Editor > UI scale, or ⌘= / ⌘- / ⌘0), kept per browser. Touch screens start at 125%
- WebIDE on tablets: narrow windows (a tablet held upright) get the side bar as a drawer that closes when a file opens; touch-sized rows and buttons; a long press opens the context menu; Info / Definition / Back buttons in the status bar; the layout stays above the on-screen keyboard
- Side bar and panel resize with touch and pen too
- Fix: View: Toggle Side Bar now hides the side bar
- The editor font size commands are in the command palette without shortcuts (the shortcuts zoom the whole IDE)

## 0.14.0

- Home screen: new **Keyboard Mode** and **Remote**; the order is Apps, WebIDE, Files, Keyboard Mode, Remote, Network, Tools, Settings
- Keyboard Mode: the Cardputer types on a computer, phone or tablet over the USB cable or Bluetooth. USB works in either USB port mode: the port becomes a USB keyboard while the screen is open and goes back to network or serial afterwards. Bluetooth pairing shows a 6-digit code to type on the computer; pairings are kept, and can be forgotten from the screen. G0 leaves (Esc is sent as a key)
- Remote: IR remotes of learned buttons, saved in CardputerIDE/remotes. Learning reads NEC codes or raw timings with an IR receiver module on a free pin (picked on the screen); NEC codes can also be typed in. Buttons are sent from the IR LED
- Files: a "USB drive" row at the top opens USB drive mode (no longer under Settings)
- Network > Diagnostics: the Wi-Fi tools (scanner, channels, signal, ping, speed test, LAN devices) moved here from Tools
- Tools keeps the simple tests and meters: Bluetooth (scanner, serial), Ports, Audio, Sensors, Device (the IR remote tool is now "IR tester")

## 0.13.0

- WebIDE autocomplete for C and Python: SDK functions (adds the missing `#include`), struct fields after `.` / `->` and in `{ .field = }` initializers, module and class members, `#include` and `import` names
- Apps can use files on the SD card (`/sdcard` only): C through `stdio.h` / `unistd.h` / `sys/stat.h`, Python through `open()` and `os`; Python also gets `json`
- Apps can make HTTP and HTTPS requests: `esp_http_client.h` in C (certificates checked with ESP-IDF's bundle), `requests` in Python
- Parts: WS2812 / SK6812 LED strips (`led_strip.h`, `neopixel`), servos (`iot_servo.h`, `servo`), IR remote send and receive (`ir_remote.h`, `ir`), Grove SHT3x / SHT4x and BMP280 sensors (`sht3x.h`, `bmp280.h`, `sht3x`, `bmp280`)
- Python libraries in `sdk/python/lib` (servo, sht3x, bmp280) are added to an app's bundle when it imports them
- Tutorials 12-17: files, web, LED strip, servo, IR remote, ENV sensor

## 0.12.5

- More free memory: code that doesn't need to run with the flash cache off moved from RAM to flash (FreeRTOS, ring buffer and heap functions; static RAM 143.6 KB → 119.8 KB)
- The app runner thread (16 KB stack) exists only while an app runs; if there is no room for it the run reports "not enough memory"
- Network = Off unloads the Wi-Fi driver; it loads again when the radio is needed (Wi-Fi, hotspot, scans)
- The USB watcher shares the power task instead of having its own
- Settings > System monitor, page 3: every task with the least stack it had free; also `GET /tasks`

## 0.12.4

- WebIDE Vim: Space is the leader key (settings.json `"leader"`); Space h (or K) shows info for the word under the cursor, Space l formats the document, Space alone lists the leader keys in the status bar
- WebIDE jump list as in Vim: Ctrl+O / Ctrl+I go back and forward across files (go to definition, file switches, G, gg, search, % …); Alt+Left / Alt+Right without Vim
- Info and hover cover local variables and function parameters, with their type
- Read-only tabs (SDK headers, system files) keep the cursor, Vim motions and search; only edits are blocked

## 0.12.3

- WebIDE code navigation: hover info (declaration + description) for C and Python, go to definition into the SDK headers, Python module stubs or the app's own files (F12, Ctrl/Cmd+click, Vim gd; Alt+Left back), missing #include hints with a quick fix
- Doc comments for the older SDK headers (gpio, FreeRTOS, esp_err, soc)

## 0.12.2

- Esc or G0 always stop a running app (from Apps or from Run), also one that reads the keyboard or the keyboard chip itself
- G0 no longer has to be held
- Tutorial 02 reads G4 on the top header instead of G0

## 0.12.1

- WebIDE no longer stops after 30 min unused: it runs until Esc on the Cardputer

## 0.12.0

- Device API for apps: C apps use real ESP-IDF drivers (LEDC, ADC oneshot + calibration, I2C master, esp_lcd panel, esp_codec_dev) and an esp-bsp style board header
- Python apps get `machine` (Pin, PWM, ADC, I2C, I2S), `framebuf`, `random`, `lcd` and `cardputer`
- Eleven tutorials, each in C and Python, created in src/tutorials when the IDE first opens (`Tutorials: Restore Originals` brings them back)
- Run starts an app without installing it, Install puts it on the Apps screen
- Hold G0 for 1 s to stop any app (0.12.2: Esc or a G0 press)

## 0.11.11

- WebIDE live check: C and Python errors marked while you type, all in the browser (C: the browser compiler, unsupported calls too; Python: the firmware's own MicroPython compiler as pycheck.wasm, plus warnings for modules the Cardputer lacks)
- Python builds stop on syntax errors

## 0.11.10

- WebIDE: Auto save in Settings > Editor (off by default; writes a file 1 s after typing stops and when the IDE goes to the background; settings.json still saves by hand)
- Typing during a save no longer marks the file as saved

## 0.11.9

- Tools > Ports > Voltmeter: six inputs (G1, G2, G3-G6) 10 times a second with min / max / average, a divider ratio per input for higher voltages (kept), a 24 s graph per input, CSV log to the SD card once a second (CardputerIDE/logs/volt_NNN.csv)
- Every ADC1 pin gets its own calibration

## 0.11.8

- `< value >` rows step with the left / right arrows too (right = next, left = previous; Enter still goes to the next) on every screen: Display & power, GPIO tester, serial terminal, logic analyzer, USB port, Wi-Fi

## 0.11.7

- GPIO tester: the top 14-pin header too (G3, G4, G5, G6, G13, G15 next to Grove G1, G2), input changes counted by interrupt with 20 ms debounce, live value 10 times a second

## 0.11.6

- Charge mode (0.11.5) taken out again: deep sleep is always plain deep sleep (it charges faster than any awake mode), WebIDE opens on the Wi-Fi button

## 0.11.4

- Only G0 wakes deep sleep and a screen turned off with G0 (an idle screen-off still wakes on any key)

## 0.11.3

- Wi-Fi modem power save while the screen is off (not while WebIDE runs)

## 0.11.2

- G0 on the home screen: short press = screen off (any key back), hold 1 s = deep sleep

## 0.11.1

- Level: bubble moves left when X grows

## 0.11.0

- Tools in six categories (Wi-Fi: scanner, channels, signal meter, ping, speed test, LAN devices; BLE: scanner, keyboard, serial; Ports: serial terminal, I2C scan / registers, GPIO tester, logic analyzer; Audio: speaker, mic, spectrum, recorder; Sensors: motion, level; Device: keyboard, display, IR, SD speed), all of them only use memory while open

## 0.10.1

- Motion sensor ball follows the right axes

## 0.10.0

- Files: SD card browser with copy / move / rename / delete, and a vim-style text editor
- USB drive mode: the SD card as a drive on the computer, next to the USB network
- Tools: keyboard, display, speaker, microphone, motion sensor, IR, Grove I2C scan, SD speed
- Settings: system monitor and auto start
- WebIDE as three buttons; button rules on every screen (`>` opens, `< value >` steps with Enter or the arrows)
- Home: Apps, WebIDE, Files, Network, Tools, Settings

## 0.9.x and earlier

- LCD column offset 40, as in M5GFX (39 left stray pixels along the right edge)
- Whole LCD RAM blanked at boot
- Status icons kept off the bezel
- WebIDE mode: the web server runs only while WebIDE is open on the Cardputer and a way in (Wi-Fi / Hotspot / USB cable) was started; no deep sleep while it runs, it stops after 30 min unused (removed in 0.12.1), the hotspot goes off with it, the browser shows how to restart it
- WebIDE screen: Connection (Wi-Fi / Hotspot / USB, switches at once) + Settings (address, password)
- Address on the bottom line
- QR codes removed
- Brightness scale starts where the panel is still lit (defaults 70 % / dimmed 25 %)
- Charging bolt from a sustained plug-in voltage step or a slow rise (5-minute window) and kept across soft reboots
- Charging bolt within seconds of plugging in (voltage jump)
- Battery level follows a charger too (3-point hysteresis instead of down-only)
- Charging guessed from a rising voltage
- FAT buffers sized to the SD card (512 B, not 4 KB)
- No TLS update check at boot unless the IDE is missing (kept the heap from splitting)
- Idle: dim after 1 min, screen off after 10 min, sleep after 1 h, the same on USB
- Boot logs free RAM per step
- 8 KB more free while a C app runs (one wasm exec env, not two)
- Steadier battery level (slow average; on battery it only goes down, on USB only up)
- WebAssembly linear memory really comes from the reserved app block (os_mmap wrapped)
- IDE sign-in survives reboots and updates
- A 72 KB block for the running app is reserved at boot (the heap was getting split into pieces)
- Wi-Fi code in flash and fewer Wi-Fi buffers
- No Wi-Fi scans while an app runs
- Every screen in the home screen's colours
- Wi-Fi icon for connected / connecting / not connected
- 2 s boot logo
- WebIDE address editable on the Cardputer
- IDE status popover (battery, memory, SD, Wi-Fi)
- Fixed the crash after joining Wi-Fi (update check read the SD card with interrupts off)
- No Wi-Fi modem power save (crashed right after joining)
- Crash dumps saved to flash (GET /coredump)
- Network mode (Wi-Fi / Hotspot / Off, hotspot off by default and off after 10 min unused, Wi-Fi radio sleeps when there is nothing to join)
- WebIDE shows every way in (USB, Wi-Fi, hotspot) and walks through setting one up
- Screen stays on while a computer is connected over USB
- IPv6 link-local so mDNS answers AAAA (name lookups took 5 s)
- USB network sends queued frames back to back (was dropping them: pages took 10+ s)
- mDNS name `cardputer-ide.local` (also over the USB cable)
- Backlight PWM at 256 Hz (at 5 kHz the screen stayed dark)
- Screen brightness and automatic dim / off / sleep
- IDE settings dialog (all settings and device control)
- Dark / light theme
- Internet updates
- App icon grid
- USB network
- OTA
