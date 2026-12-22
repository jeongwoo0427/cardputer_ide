# Tutorials

Small apps that walk through the Cardputer's hardware, one topic at a time. Every
lesson comes twice, with the same topic and the same behaviour:

- `NN_topic_c` in C, using the ESP-IDF drivers (`driver/gpio.h`, `driver/ledc.h`,
  `esp_adc/...`, `driver/i2c_master.h`, `esp_lcd_panel_ops.h`) and the board's
  `bsp/esp-bsp.h`, the same APIs real ESP32 firmware uses
- `NN_topic_py` in MicroPython, using `machine` (Pin, PWM, ADC, I2C, I2S), `framebuf`,
  and two board modules: `lcd` (the screen) and `cardputer` (keys, pins, chips)

Each lesson folder is a project with its own `app.json`. Open a lesson's `main.c` or `main.py` and press **Run** (Ctrl/Cmd+Enter). Run builds the
app and starts it on the Cardputer without adding it to the Apps screen; use
**App: Install on Cardputer** if you want to keep one there.

| # | Lesson | You learn |
|---|--------|-----------|
| 01 | hello | printing, waiting, measuring time |
| 02 | button | GPIO input, pull-ups, edges, debouncing (G4 on the top header, a wire to GND) |
| 03 | backlight | PWM: dimming the screen's backlight |
| 04 | display | RGB565 colours, drawing rectangles and bitmaps |
| 05 | text | fonts, formatting numbers, updating part of the screen |
| 06 | keys | key events, timeouts, arrow keys, moving a square |
| 07 | keyboard_chip | I2C registers: reading the TCA8418 keypad chip yourself |
| 08 | sound | samples, sine waves, the speaker codec |
| 09 | battery | the ADC, calibration, voltage dividers |
| 10 | motion | the BMI270 motion sensor, raw values to real units |
| 11 | game | a game loop that uses everything above |
| 12 | files | reading and writing files on the SD card (`/sdcard`) |
| 13 | web | HTTP and HTTPS requests, JSON replies (needs Wi-Fi) |
| 14 | led_strip | WS2812 / NeoPixel RGB LED strips on G2 |
| 15 | servo | servo motors: pulse widths and smooth moves |
| 16 | ir_remote | IR remote: NEC send from the IR LED, receive with a module on G1 |
| 17 | env_sensor | Grove ENV units: temperature, humidity, air pressure |
| 18 | synth | the synthesizer: melodies as text, chords, sounds and knobs, notes from the keyboard |

Stopping an app: Esc or the G0 button on the Cardputer (always, whatever the app
reads), or Stop in the IDE.

These files are yours to change. **Tutorials: Restore** (command palette) writes
the original lessons back, replacing your changes to them.
