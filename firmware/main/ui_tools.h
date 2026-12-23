/*
 * Tools: shared pieces of the tool screens (ui_tools*.c).
 * Every tool allocates what it needs when it opens and frees it when it closes:
 * nothing stays in memory between uses (Bluetooth included).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"

/* ---- audio: ES8311 codec + I2S (speaker out on G42, mic in on G46) ---- */
typedef struct {
    i2c_master_dev_handle_t codec;
    i2s_chan_handle_t ch;
    bool tx;
    uint32_t rate;
} tools_audio_t;

/* tx = speaker, else microphone; false with a message already shown (ttl NULL: no message) */
bool tools_audio_open(tools_audio_t *a, bool tx, uint32_t rate, const char *ttl);
/* the same with bufs DMA buffers of frames each (tools_audio_open: 4 x 256, ~23 ms at
 * 44.1 kHz; more rides out slow SD reads, at the cost of latency and RAM: 4 bytes a frame) */
bool tools_audio_open_ex(tools_audio_t *a, bool tx, uint32_t rate, const char *ttl, int bufs, int frames);
void tools_audio_close(tools_audio_t *a);
/* The speaker plays at the user's volume (Fn+[ / Fn+], Settings) and follows it while open.
 * An alarm (Clock timer) still sounds when muted, at the level from before. */
void tools_audio_alarm(tools_audio_t *a);
/* blocking tone (speaker open at a->rate) */
void tools_audio_tone(tools_audio_t *a, int hz, int ms, int amp);

/* level of int16 samples in dBFS; *peak: the peak in % of full scale (may be NULL) */
int tools_rms_db(const int16_t *s, int n, int *peak);
/* BMI270 on the internal bus: load its config, accel +-8 g and gyro +-2000 dps on */
bool tools_imu_init(i2c_master_dev_handle_t d);

/* ---- small I2C helpers on the internal bus ---- */
i2c_master_dev_handle_t tools_dev_open(uint8_t addr);
bool tools_wr8(i2c_master_dev_handle_t d, uint8_t reg, uint8_t v);
bool tools_rd(i2c_master_dev_handle_t d, uint8_t reg, uint8_t *out, size_t n);

/* ---- tile grid (category screens): items with an icon and a name ---- */
typedef struct {
    const uint16_t *icon;
    const char *name;
    const char *about;      /* one line in the hint row */
} tools_tile_t;
/* returns the chosen index or -1; *sel keeps the cursor */
int tools_tiles(const char *ttl, const tools_tile_t *t, int n, int *sel);

/* ---- the tools themselves ---- */
void tool_wifi_scan(void);
void tool_wifi_channels(void);
void tool_wifi_signal(void);
void tool_wifi_ping(void);
void tool_wifi_speed(void);
void tool_wifi_lan(void);

void tool_ble_scan(void);
void tool_ble_serial(void);

/* ---- Keyboard Mode (ui_keyboard.c) over Bluetooth (ui_tools_ble.c) ---- */
bool ui_ble_kbd_open(void);                 /* false with a message already shown */
/* 0 waiting for a computer, 1 connecting / pairing (*passkey: code to type there, 0 =
 * none yet), 2 ready for keys */
int ui_ble_kbd_state(uint32_t *passkey);
bool ui_ble_kbd_send(uint8_t mod, uint8_t code);
void ui_ble_kbd_close(void);
bool ui_ble_forget_all(void);               /* drop every saved pairing */

/* Wi-Fi diagnostics, opened from the Network screen */
void tools_wifi_screen(void);

void tool_serial(void);
void tool_i2c_scan(void);
void tool_i2c_explorer(void);
void tool_gpio(void);
void tool_logic(void);
void tool_volt(void);
