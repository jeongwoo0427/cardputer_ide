/*
 * Device API for the Python modules (moddev.c): pf_appapi with plain C types, because
 * moddev.c is also preprocessed on the build host (qstr scan) without ESP-IDF headers.
 * Return values are esp_err_t codes (0 = OK) unless said otherwise.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* display */
void pf_py_lcd_fill(int x, int y, int w, int h, int rgb565);
void pf_py_lcd_text(int x, int y, const char *s, int fg, int bg, int font);
/** RGB565 pixels as framebuf.RGB565 keeps them (low byte first). */
int  pf_py_lcd_blit(int x, int y, int w, int h, const uint8_t *buf);
void pf_py_lcd_brightness(int pct);
/* LEDC */
int  pf_py_ledc_timer(int timer, int bits, uint32_t hz);
int  pf_py_ledc_channel(int ch, int gpio, int timer, uint32_t duty);
int  pf_py_ledc_duty(int ch, uint32_t duty);
int  pf_py_ledc_set_freq(int timer, uint32_t hz);
int  pf_py_ledc_stop(int ch);
/* ADC1 */
int  pf_py_adc_read(int ch, int atten, int *raw);
int  pf_py_adc_mv(int ch, int atten, int raw, int *mv);
/* I2C: bus / device ids, 0 = failed */
int  pf_py_i2c_bus(int sda, int scl, uint32_t hz);
int  pf_py_i2c_add(int bus, int addr, uint32_t hz);
int  pf_py_i2c_xfer(int dev, const uint8_t *w, size_t wl, uint8_t *r, size_t rl);
int  pf_py_i2c_probe(int bus, int addr);
/* keyboard */
void pf_py_kbd_raw(void);
bool pf_py_key(int timeout_ms, int *key, int *mods, int *row, int *col, bool *pressed);
/* audio */
int  pf_py_audio_open(bool tx, uint32_t rate, int channels);
int  pf_py_audio_io(bool tx, uint8_t *buf, size_t len, size_t *done);
int  pf_py_audio_volume(int pct);
int  pf_py_audio_master(void);
int  pf_py_audio_gain(int db);
void pf_py_audio_close(bool tx);
/* motion sensor */
int  pf_py_imu_init(void);
/* moddev.c: forget the PWM bookkeeping of the last app */
void pf_py_dev_reset(void);
/* a stop request (Stop / G0) is pending: long calls give up */
bool pf_py_stopping(void);

/* HTTP / HTTPS (pf_appapi's esp_http_client table); id > 0, or -esp_err_t */
int  pf_py_http_new(const char *url, int method, int timeout_ms);
int  pf_py_http_header(int id, const char *key, const char *value);
int  pf_py_http_open(int id, int write_len);
int  pf_py_http_write(int id, const void *buf, int len);
long long pf_py_http_fetch(int id);
int  pf_py_http_read(int id, void *buf, int len);
int  pf_py_http_status(int id);
int  pf_py_http_redirect(int id);
int  pf_py_http_close(int id);
void pf_py_http_cleanup(int id);

/* LED strips and IR (pf_appapi_parts.c) */
int  pf_py_strip_new(int gpio, int n, int bpp, int order);
int  pf_py_strip_set(int id, int index, int r, int g, int b, int w);
int  pf_py_strip_get(int id, int index, uint8_t rgbw[4]);
int  pf_py_strip_refresh(int id);
int  pf_py_strip_del(int id);
int  pf_py_ir_send_nec(int addr, int cmd);
int  pf_py_ir_send_raw(const uint16_t *us, int count, int carrier_hz);
int  pf_py_ir_rx_start(int gpio);
int  pf_py_ir_rx_raw(uint16_t *out, int max, int timeout_ms);
int  pf_py_ir_rx_nec(uint16_t *addr, uint8_t *cmd, int timeout_ms);
void pf_py_ir_rx_stop(void);
