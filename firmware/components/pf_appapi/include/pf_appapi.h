#pragma once
/*
 * Device API for apps. The C (WebAssembly) imports in pf_wasm and the Python modules
 * in pf_python are thin layers over these; they keep the ESP-IDF / MicroPython names,
 * this keeps the checks and the bookkeeping. Coordinates are clipped to the screen.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "pf_kbd.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PF_APP_LCD_W 240
#define PF_APP_LCD_H 135

/** The app has ended: give back everything it took (runner, after every run). */
void pf_appapi_reset(void);

/* ---- display ---- */
/** The app draws from now on: the firmware stops drawing and keeps the screen on. */
/** Python REPL, after each statement: keyboard and screen back to the terminal; true if it drew. */
bool pf_appapi_repl_pause(void);
void pf_appapi_display_claim(void);
bool pf_appapi_display_owned(void);
/** Pixels in panel order (RGB565, high byte first), like esp_lcd_panel_draw_bitmap. */
esp_err_t pf_appapi_lcd_draw(int x0, int y0, int x1, int y1, const void *px);
/** A filled rectangle, colour as a plain RGB565 value. */
void pf_appapi_lcd_fill(int x, int y, int w, int h, uint16_t rgb565);
/** Text in the firmware's fonts: font 0 = 7x12, 1 = 12x20. */
void pf_appapi_lcd_text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font);
/** Backlight 0-100 % (0 = off) for as long as the app runs. */
void pf_appapi_brightness(int pct);

/* ---- LEDC (PWM); timer 1 and channel 1 are the backlight's ---- */
esp_err_t pf_appapi_ledc_timer(int timer, int bits, uint32_t hz);
esp_err_t pf_appapi_ledc_channel(int ch, int gpio, int timer, uint32_t duty, int hpoint);
esp_err_t pf_appapi_ledc_set_duty(int ch, uint32_t duty);
esp_err_t pf_appapi_ledc_update_duty(int ch);
uint32_t pf_appapi_ledc_get_duty(int ch);
esp_err_t pf_appapi_ledc_set_freq(int timer, uint32_t hz);
esp_err_t pf_appapi_ledc_stop(int ch, int idle_level);

/* ---- ADC1 (channel 0-9 = GPIO1-10; 9 is the battery, halved) ---- */
esp_err_t pf_appapi_adc_read(int ch, int atten, int *raw);
esp_err_t pf_appapi_adc_to_mv(int ch, int atten, int raw, int *mv);

/* ---- I2C ---- */
#define PF_APP_BUS_INTERNAL 1   /* G8 SDA / G9 SCL: keyboard 0x34, codec 0x18, IMU 0x69 */
#define PF_APP_BUS_GROVE    2   /* G2 SDA / G1 SCL */
/** A bus by its pins: internal or Grove (made on first use). Returns a bus id or 0. */
int pf_appapi_i2c_bus(int sda, int scl, uint32_t hz);
esp_err_t pf_appapi_i2c_bus_del(int bus);
/** A device on a bus: returns a device id or 0. */
int pf_appapi_i2c_add(int bus, uint16_t addr, uint32_t hz);
esp_err_t pf_appapi_i2c_rm(int dev);
/** Write w (wl bytes), then read rl bytes into r (either may be empty). */
esp_err_t pf_appapi_i2c_xfer(int dev, const uint8_t *w, size_t wl, uint8_t *r, size_t rl, int timeout_ms);
esp_err_t pf_appapi_i2c_probe(int bus, uint16_t addr, int timeout_ms);

/* ---- keyboard ---- */
/** The app reads the TCA8418 itself (I2C 0x34 on the internal bus); G0 still stops it. */
void pf_appapi_kbd_raw(void);
/** The next key event (presses and releases), up to timeout_ms; false if none. */
bool pf_appapi_key(pf_key_t *k, int timeout_ms);

/* ---- audio (ES8311 + I2S, 16-bit) ---- */
esp_err_t pf_appapi_audio_open(bool tx, uint32_t rate, int channels);
esp_err_t pf_appapi_audio_write(const void *buf, size_t len, size_t *done, int timeout_ms);
esp_err_t pf_appapi_audio_read(void *buf, size_t len, size_t *done, int timeout_ms);
esp_err_t pf_appapi_audio_volume(int pct);   /* 0..100: a share of the user's volume */
int pf_appapi_audio_master(void);              /* the user's volume 0..100 (0 = muted) */
esp_err_t pf_appapi_audio_gain(int db);
void pf_appapi_audio_close(bool tx);

/* ---- motion sensor ---- */
/** Load the BMI270's config and turn on accel (+-8 g, 100 Hz) and gyro (+-2000 dps, 200 Hz). */
esp_err_t pf_appapi_imu_init(void);

/* ---- HTTP / HTTPS (esp_http_client; HTTPS checked against the certificate bundle).
 * Ids 1..2; methods are esp_http_client_method_t values. Closed by pf_appapi_reset(). ---- */
int pf_app_http_new(const char *url, int method, int timeout_ms);   /* id, or -esp_err_t */
esp_err_t pf_app_http_set_url(int id, const char *url);
esp_err_t pf_app_http_set_method(int id, int method);
esp_err_t pf_app_http_set_timeout(int id, int ms);
esp_err_t pf_app_http_set_header(int id, const char *key, const char *value);
esp_err_t pf_app_http_set_post(int id, const void *data, int len);  /* copied */
esp_err_t pf_app_http_perform(int id);
esp_err_t pf_app_http_open(int id, int write_len);
int pf_app_http_write(int id, const void *buf, int len);
int64_t pf_app_http_fetch_headers(int id);
int pf_app_http_read(int id, void *buf, int len);
int pf_app_http_read_response(int id, void *buf, int len);
int pf_app_http_status(int id);
int64_t pf_app_http_content_length(int id);
bool pf_app_http_is_chunked(int id);
esp_err_t pf_app_http_redirect(int id);
esp_err_t pf_app_http_close(int id);
esp_err_t pf_app_http_cleanup(int id);
void pf_app_http_reset(void);

/* ---- WS2812 / SK6812 LED strips on a free pin (RMT); ids 1..2 ----
 * bpp 3 (RGB) or 4 (RGBW); order 0 = GRB (WS2812), 1 = RGB */
int pf_app_strip_new(int gpio, int n, int bpp, int order);           /* id, or -esp_err_t */
esp_err_t pf_app_strip_set(int id, int index, uint8_t r, uint8_t g, uint8_t b, uint8_t w);
esp_err_t pf_app_strip_get(int id, int index, uint8_t rgbw[4]);
int pf_app_strip_len(int id);
esp_err_t pf_app_strip_refresh(int id);
esp_err_t pf_app_strip_clear(int id);
esp_err_t pf_app_strip_del(int id);

/* ---- IR remote: send from the IR LED (G44); receive with a module on a free pin ---- */
esp_err_t pf_app_ir_send_nec(uint16_t addr, uint8_t cmd);
/** marks / spaces in us, starting with a mark (up to 255); carrier 0 = 38 kHz */
esp_err_t pf_app_ir_send_raw(const uint16_t *us, int count, uint32_t carrier_hz);
esp_err_t pf_app_ir_rx_start(int gpio);
int pf_app_ir_rx_raw(uint16_t *out, int max, int timeout_ms);       /* count; 0 = timeout */
int pf_app_ir_rx_nec(uint16_t *addr, uint8_t *cmd, int timeout_ms); /* 1 frame, 2 repeat, 0 none */
void pf_app_ir_rx_stop(void);
void pf_app_parts_reset(void);

/* ---- synthesizer (pf_appapi_synth.c, engine: pf_synth). Opens the speaker on first use. ---- */
esp_err_t pf_app_synth_open(void);
/** A built-in sound ("epiano", "bass", ...) or one saved by the Synth app. */
esp_err_t pf_app_synth_instrument(const char *name);
/** Turn a knob of the sound: "cutoff", "attack", ... (pf_synth.h). */
esp_err_t pf_app_synth_set(const char *key, float v);
/** Start playing music text (returns at once); a parse error is in errmsg. */
esp_err_t pf_app_synth_play(const char *music, char *errmsg, size_t n);
/** A melody saved by the Synth app (synth/melodies/<name>.txt), with its sound. */
esp_err_t pf_app_synth_play_file(const char *name, char *errmsg, size_t n);
bool pf_app_synth_playing(void);
void pf_app_synth_note_on(int note, int velocity);   /* velocity 1..127 */
void pf_app_synth_note_off(int note);
void pf_app_synth_stop(void);
void pf_app_synth_reset(void);

#ifdef __cplusplus
}
#endif
